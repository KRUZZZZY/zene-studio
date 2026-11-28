FIXED

# Cluster new-p22-35: monitor.control_room accepted a NaN or infinite trim / dim level

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-35.r1/logs/`. Every command below cites its
log file there and the EXIT code it printed.

## Verdict: REAL, fixed

The reported line is the `trim_db` clamp. Before the fix it read
(`src/core/ControlCommandsMixerMeters.cpp:188-190`):

```cpp
if (args.contains(QStringLiteral("trim_db"))) { s.trimsDb[s.speaker] = static_cast<float>(std::clamp(args.value(QStringLiteral("trim_db")).toDouble(), -24.0, 12.0)); }
s.dim = args.value(QStringLiteral("dim")).toBool(s.dim);
s.dimDb = static_cast<float>(std::clamp(args.value(QStringLiteral("dim_db")).toDouble(s.dimDb), -60.0, 0.0));
```

`std::clamp` compares with `<`/`>`, and every comparison with a NaN is false, so the clamp returns the
NaN unchanged; an infinity is clamped to the range end. Nothing before the handler refuses it either:
`validateArgs` accepts any `isDouble()` as a `number` (`src/core/ControlSchema.cpp:33`) and
`numberProperty()` declares only `{"type":"number"}`, no minimum/maximum
(`src/core/ControlVocabulary.cpp:80-83`), so `checkRange` (`src/core/ControlSchema.cpp:87-100`) has
nothing to compare.

Two things then went wrong in the same call, and the later one is not visible in the reply:

- the reply (`src/core/ControlCommandsMixerMeters.cpp:194`, `controlRoomReport`) is built from the same
  local `s`, so it carried the NaN - a number the wire format cannot represent;
- `controlroom::setState` replaces a non-finite trim and `dimDb` with `0.f`
  (`src/core/ControlRoom.cpp:76-77`), so the state did **not** keep the NaN: it silently reset the
  speaker's calibration to 0 dB (the trim is also written to the `controlroom/trims` preference,
  `src/core/ControlRoom.cpp:79-82`).

That is the damage the regression test measures: with the product change reverted,
`afterNanTrim.trimsDb[1]` is `0` where the test had just set `3` (`test-9.log`, EXIT=8, quoted below).
The audio gain itself was already safe - `setState`'s sanitiser, the outcome of the earlier cluster
`new-p12-59`, keeps `publish()` finite - so this is not an audio-crash finding; it is an accepted
invalid argument, a reply that contradicts the stored state, and a lost calibration.

The contract the handler now follows is the one its sibling `mixer.set_strip` already follows for
`trim_db`: a non-finite dB value is refused `invalid_args`
(`src/core/ControlCommandsMixerStrip.cpp:237-248` check `std::isfinite` in `finiteStripSettings`, and
`:293-297` returns `ControlErrorKind::InvalidArgs`). `MixerStripTest::rejectsNonFiniteStripSettings`
(`tests/src/core/MixerStripTest.cpp:177-191`) pins that for the sibling.

Why this is not ALREADY-FIXED: the earlier cluster (`docs/qwen-fixes-2026-10/cluster-new-p12-59.md`,
`docs/bunny-fixes-2026-10-05/control/batch-09.md` cluster 4998) hardened `controlroom::setState` and
the preferences loader. It did not touch the handler, which still accepted the value and answered with
it. `test-9.log` shows the pre-fix handler still changing state, so the reported acceptance is live on
this branch.

## The fix

`src/core/ControlCommandsMixerMeters.cpp:178-189` adds one file-local helper, and `:201-206` uses it for
both dB arguments before anything is written:

```cpp
bool dbArgument(const QJsonObject& args, const QString& name, double low, double high, float* out)
{
	if (!args.contains(name)) { return true; }
	const double db = args.value(name).toDouble();
	if (!std::isfinite(db)) { return false; }
	*out = static_cast<float>(std::clamp(db, low, high));
	return true;
}
...
	if (!dbArgument(args, QStringLiteral("trim_db"), -24.0, 12.0, &s.trimsDb[s.speaker])
		|| !dbArgument(args, QStringLiteral("dim_db"), -60.0, 0.0, &s.dimDb))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'trim_db' (-24..12) and 'dim_db' (-60..0) are finite numbers in dB"));
	}
```

The refusal happens before `controlroom::setState`, so a failed call changes no trim, no `dim`, no
`dimDb`, and writes no preference. Finite values keep the exact behaviour they had: the same
`std::clamp` to `-24..12` / `-60..0` dB, and an absent key keeps the state's value. Out-of-range
finite values are still clamped rather than refused - that is the documented clamp the command, its
schema and `setState` share, and refusing them would be a behaviour change outside this bug.

No command id, argument schema, result schema or description changed, so
`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched
(`ControlCommandsSnapshot` passed, `test-5.log` EXIT=0).

## Where the regression lives

`tests/src/core/ControlRoomTest.cpp:109` `theControlRoomRefusesNonFiniteDb` - the existing test target
for this area, already registered in `tests/CMakeLists.txt:1084`, `tests/fork-sources.txt` and
`tests/all-sources.txt`. The file gained a `ControlRegistry::setReady(true)`/`setReady(false)` pair in
`initTestCase`/`cleanupTestCase` so the command surface is addressable (`MixerToolsTest` does the same).

## Test matrix

| path | what the case drives | result with the fix |
|---|---|---|
| normal | `trim_db: 3.0` on speaker B is accepted and stored (`:114`) | PASS |
| failure | `trim_db` NaN and +inf, `dim_db` -inf (with `dim`) and NaN are refused `invalid_args` (`:115-124`) | PASS |
| failure, state | the refused calls leave the trim at 3 dB and `dim`/`dimDb` exactly as they were (`:116-123`) | PASS |
| exhaustive / reconfiguration | not applicable: the monitor has three fixed speakers and no pool, generator or channel list to exhaust; the case drives speakers B and C, so a refusal for B cannot leak into another speaker's trim | - |
| range edge | finite and out of range, `trim_db: 100.0`, still clamps to 12 dB (`:127-128`) | PASS |
| audio thread | the handler runs on the UI thread (`ControlRegistry::runOnUiThread`, `src/core/ControlRegistry.cpp:219`); no audio-path file changed; the case never calls `controlroom::apply` | - |
| platforms | the new code is `std::isfinite` and `std::clamp` (`<cmath>`/`<algorithm>` already included); the test uses `<limits>`, `QJsonObject` and `QtTest` only - no Qt-6-only API. Built here with GCC/Qt 6.12 only; MSVC/macOS were not exercised in this session | - |

## Exact commands and EXIT codes

The authoritative cycle, with the final test file and the final product change:

- RED, product change reverted: `git apply -R .../logs/fix.patch` - `APPLY_R_EXIT=0`
- `cmake --build build --target ControlRoomTest -j4 > .../logs/build-7.log 2>&1` - `BUILD_EXIT=0`
- `cd build/tests && ctest -R '^ControlRoomTest$' --output-on-failure > .../logs/test-9.log 2>&1` -
  `TEST_EXIT=8`
  ```
  FAIL!  : ControlRoomTest::theControlRoomRefusesNonFiniteDb() Compared floats are not the same (fuzzy compare)
     Actual   (afterNanTrim.trimsDb[1]): 0 (0x0p+0)
     Expected (3.f)                    : 3 (0x1.8p+1)
     Loc: [../../tests/src/core/ControlRoomTest.cpp(117)]
  Totals: 3 passed, 1 failed, 0 skipped, 0 blacklisted, 731ms
  ```
- GREEN, product change restored: `git apply .../logs/fix.patch` - `APPLY_EXIT=0`
- `cmake --build build --target zene ControlRoomTest MixerToolsTest -j4 > .../logs/build-8.log 2>&1` -
  `BUILD_EXIT=0`
- `cd build/tests && ctest -R '^(ControlRoomTest|MixerToolsTest)$' --output-on-failure > .../logs/test-10.log 2>&1` -
  `TEST_EXIT=0`, 2/2 passed (`MixerToolsTest`, `ControlRoomTest`)
- `cd build/tests && ./ControlRoomTest > .../logs/test-11.log 2>&1` - `DIRECT_EXIT=0`,
  `PASS : ControlRoomTest::theControlRoomRefusesNonFiniteDb()`, `Totals: 4 passed, 0 failed`

The patch itself: `git diff -- src/core/ControlCommandsMixerMeters.cpp > .../logs/fix.patch` -
`DIFF_EXIT=0`; regenerated after the last test edit and compared with `cmp .../logs/fix.patch
.../logs/fix-now.patch` - `CMP_EXIT=0`, so the reverted/restored hunks are exactly the product change in
the tree.

Before that cycle, the first placement of the same test and the same product change (kept as an
independent RED/GREEN pair):

- `cmake --build build --target ControlRoomTest -j4 > .../logs/build-1.log 2>&1` - `EXIT=0`
- `cd build/tests && ctest -R '^ControlRoomTest$' --output-on-failure > .../logs/test-1.log 2>&1` - `EXIT=8`
  (`errorKind: 0` where `ControlErrorKind::InvalidArgs` (3) was expected)
- `cmake --build build --target zene ControlRoomTest -j4 > .../logs/build-2.log 2>&1` - `EXIT=0`
- `cd build/tests && ctest -R '^ControlRoomTest$' --output-on-failure > .../logs/test-2.log 2>&1` - `EXIT=0`
- `cmake --build build --target MixerToolsTest -j4 > .../logs/build-3.log 2>&1` - `EXIT=0`
- `cd build/tests && ctest -R '^(ControlRoomTest|MixerToolsTest)$' --output-on-failure > .../logs/test-3.log 2>&1` - `EXIT=0`
- `cd build/tests && ./ControlRoomTest > .../logs/test-4.log 2>&1` - `EXIT=0`
- `cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure > .../logs/test-5.log 2>&1` - `EXIT=0`
- `git apply -R .../logs/fix.patch`; `cmake --build build --target ControlRoomTest -j4 > .../logs/build-4.log 2>&1`;
  `ctest -R '^ControlRoomTest$' --output-on-failure > .../logs/test-6.log 2>&1` - `BUILD_EXIT=0`, `TEST_EXIT=8`
- `git apply .../logs/fix.patch`; `cmake --build build --target zene ControlRoomTest MixerToolsTest -j4 > .../logs/build-5.log 2>&1`;
  `ctest -R '^(ControlRoomTest|MixerToolsTest)$' --output-on-failure > .../logs/test-7.log 2>&1` - `BUILD_EXIT=0`, `TEST_EXIT=0`

Gates, `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`:

- after the first placement: `> .../logs/gate-1.log 2>&1` - `GATE_EXIT=0`
- after the final test edit: `> .../logs/gate-2.log 2>&1` - `GATE_EXIT=0`
- with this report added (the committed state): `> .../logs/gate-3.log 2>&1` - `GATE_EXIT=0`, the table:

```
feature-check kads-new-p22-35 (base 3f0657056, 3 changed files; logs in .../build/feature-check)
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

## Completeness - every caller and sibling

- `monitor.control_room` is the only caller of `controlRoom`
  (`src/core/ControlCommandsMixerMeters.cpp:211-217`, registered once). Its other in-tree caller is the
  shell menu (`src/gui/shell/ShellMenuEntries.cpp:106-113`), which passes `trim_db` 0.0 and enum/bool
  values - all finite.
- The report-only path (`monitor.control_room` with no arguments) builds its reply from
  `controlroom::state()`, which `setState` and `loadPreferences` already keep finite
  (`src/core/ControlRoom.cpp:76-77`, `:50-55`), so it cannot emit a non-finite number.
- `controlroom::setState` keeps its own sanitiser (`src/core/ControlRoom.cpp:76-77`): the command now
  refuses, and the state path still refuses to publish anything non-finite if another caller injects
  it. Both layers agree on the same ranges.
- The wider type the value flows into is `float trimsDb[3]` / `float dimDb` in `controlroom::State`
  (`include/ControlRoom.h:44-52`); a clamped finite double always converts exactly here (magnitudes far
  below `float`'s range), and `publish()` (`src/core/ControlRoom.cpp:57-62`) now receives only finite
  values from this command.
- Sibling commands in the changed file: `mixer.send_meters` and `mixer.eq_compare` only read state and
  call `toInt` on an integer-typed argument; `browser.preview_output` resolves a channel id;
  `mixer.crossfader` is a mutating command with its own clamp - it has the same NaN-through-clamp shape
  for `position`, which is a different command and a different finding, so it is listed under
  "Other findings" and not changed here. `mixer.set_strip` (the other `trim_db` parser) already refuses
  non-finite values, as quoted above.

## No collateral damage

- Projects and saved data: the monitor state is not part of the project format (it is a preference:
  `controlroom/trims`, `controlroom/speaker`, written by `setState`). No loader, writer or project
  schema changed; the saved preference format is unchanged and `loadPreferences` still parses every
  file it parsed before.
- Legitimate callers: every finite value in range behaves identically (same clamp, same reply, same
  preference write); an out-of-range finite value still clamps, and `trim_db: 100.0` -> 12 dB is pinned
  by the new test (`:127-128`). Only NaN and the infinities - values that have no range - are refused,
  and nothing in the tree passes them.
- The refusal is all-or-nothing: the call answers `invalid_args` before `setState`, so `dim`, `mono`,
  `cut` and the other speakers' trims are unchanged. The test asserts that (`:116-123`).

## Realtime, undo and commands

- The handler runs on the UI thread; the patch adds a predicate and a typed refusal there. No audio-path
  file, mixer channel code or `controlroom::apply` was touched. Nothing new allocates, locks or logs on
  the audio thread - the only allocation is the ordinary failure message on the control thread, like the
  handler's existing `'speaker' is A, B or C` refusal.
- Undo: `monitor.control_room` is `NotMutating` in the reversibility table
  (`src/core/ControlReversibilityTableDevices.cpp:283`); a refused call records no undo step and a
  successful one still records none, exactly as before. No command was added or changed.

## Self-check

? The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  Proven twice. Final cycle: `git apply -R .../fix.patch` (`APPLY_R_EXIT=0`), rebuild (`build-7.log`
  `BUILD_EXIT=0`), `test-9.log` `TEST_EXIT=8` with `Actual (afterNanTrim.trimsDb[1]): 0` vs
  `Expected (3.f): 3`; `git apply .../fix.patch` (`APPLY_EXIT=0`), rebuild (`build-8.log`
  `BUILD_EXIT=0`), `test-10.log` `TEST_EXIT=0` (2/2) and `test-11.log` `DIRECT_EXIT=0` with
  `PASS : ControlRoomTest::theControlRoomRefusesNonFiniteDb()`. First placement: `test-1.log` `EXIT=8`
  (`errorKind` 0 vs 3), `test-2.log` / `test-6.log` / `test-7.log` as listed above.

? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  It has no clock, sleep, thread or event loop. The seam is the command surface itself:
  `ControlRegistry::instance()->invoke("monitor.control_room", args)` with fixed arguments, including
  `std::numeric_limits<double>::quiet_NaN()` and `infinity()` constructed as literals in the test
  (`:112-113`). `ControlRegistry::invoke` runs the handler inline on the calling thread because a
  test process has no other UI thread (`src/core/ControlRegistry.cpp:219-225`), and the state is read back
  synchronously from `controlroom::state()`. The test restores the captured `previous` state at the end.
  It asserts on that interface-thread state, never on audio output, so the audio device that `Engine::init`
  starts cannot make it flaky.

? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  Yes - see "Completeness": the single registration and its shell-menu caller, the report-only path, the
  `setState` sanitiser that shares the same ranges, the `float` fields the value flows into, and the
  sibling commands of the changed file (including `mixer.set_strip`, which already refuses non-finite
  `trim_db`). `mixer.crossfader`'s own NaN exposure is a separate command and is reported, not changed.

? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  Yes - see "No collateral damage". The monitor is a preference, not a project section; no loader or
  writer changed. The clamp is unchanged for every finite value, in range or out (`trim_db: 100.0` ->
  12 dB is asserted at `:127-128`), so no caller that legitimately exceeds the range is rejected.

? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
  Not applicable - the verdict is FIXED. The pre-fix handler is quoted from
  `src/core/ControlCommandsMixerMeters.cpp:188-190` at the top, and `test-9.log` shows it still changing
  the state on this branch; the earlier `setState` work (`docs/qwen-fixes-2026-10/cluster-new-p12-59.md`)
  is why the gain stayed finite, not why the handler was correct.

? Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why it is not affected).
  The check lists the `browser.*` group because `browser.preview_output` is registered in the changed
  file. None of them (`browser.browse`, `browser.categories`, `browser.category.clear`,
  `browser.category.set`, `browser.collection_remove`, `browser.collection_run`,
  `browser.collection_save`, `browser.collections`, `browser.history`, `browser.history_go`,
  `browser.index_query`, `browser.index_status`, `browser.load`, `browser.peaks`,
  `browser.peaks_start`) parses `trim_db` or `dim_db`, calls `controlroom::setState`, or shares code with
  `monitor.control_room`: they are separate files in the browser command group, and the only browser
  command in the changed file, `browser.preview_output`, takes a channel id and writes a preference, no
  number.
  Within `src/core/ControlCommandsMixerMeters.cpp`: `monitor.control_room` is the fixed one;
  `mixer.send_meters` and `mixer.eq_compare` are read-only reporters with no dB write (`send_meters` only
  formats levels); `browser.preview_output` as above; `mixer.crossfader` clamps `position` the same
  NaN-through way (`:143`), which is a real but separate exposure listed under "Other findings" - it is
  not part of this finding, and changing another command's contract here would need its own regression
  and undo review. The `mixer.*` group's dB writers live elsewhere and use the shared idiom:
  `mixer.set_strip` refuses non-finite values
  (`src/core/ControlCommandsMixerStrip.cpp:237-248`, `:293-297`).

## Other findings

- `mixer.crossfader` (`src/core/ControlCommandsMixerMeters.cpp:143`) clamps `position` with
  `std::clamp(toDouble(), -1.0, 1.0)`, and `MixerOptions::setCrossfader`
  (`include/MixerOptions.h:65`) clamps again; NaN passes both, so `position: NaN` would leave
  `MixerOptions::crossfader()` NaN and the mixer's crossfade gains NaN. Not fixed here: a different
  command with its own undo step and its own regression test.
- Not a defect, for the record: the earlier cluster's `setState` sanitiser
  (`src/core/ControlRoom.cpp:76-77`) replacing a non-finite value with 0 is what made this bug silent
  rather than audible; it stays as defence in depth.
