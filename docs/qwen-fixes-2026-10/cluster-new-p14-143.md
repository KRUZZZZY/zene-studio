FIXED

# Cluster new-p14-143: multichannel tuning bypassed the general note filters

## Verdict

REAL, and fixed at the cause. When a master has put a channel into the
multi-channel tuning system, the vendored MTS-ESP client asked only
`MTS_ShouldFilterNoteMultiChannel` and never `MTS_ShouldFilterNote`, so a note
filtered with `MTS_FilterNote(..., -1)` (all channels) - or with `MTS_FilterNote(..., channel)` -
came back unfiltered and the frequency-to-note searches returned it anyway.
All three query paths now consult both filter sets.

The finding's own reproduction is the first test slot:
`MTS_FilterNote(true, 60, -1)` + multi-channel tuning on channel 0, then
`MTS_ShouldFilterNote(client, 60, 0)` returned `false` before the fix and
returns `true` after it (logs below, EXIT 4 -> 0).

Scope note, stated plainly: nothing in this tree calls the client half yet -
`thirdparty/mts-esp/README.md:67-70` records that - so no Zene menu, command or
render path changes behaviour. What changes is the shipped client library's
contract compliance, held by the regression below.

## Evidence (file:line, base = 34b5e30a24)

| Claim | Where |
| --- | --- |
| Base returned ONLY the multi-channel filter when the channel was in the multi-channel system | `thirdparty/mts-esp/libMTSClient.cpp:424-430` (base), `return global.ShouldFilterNoteMultiChannel ...` at `:429`; the general query was the `else` branch at `:432` |
| Base frequency-to-note consulted one filter set per branch | base `:463-468` (multi-channel branch: multi-channel filter only), `:470-475` (general branch: general filter only), and the pair-walking overload at `:543-547` (multi-channel filter only) |
| The master contract says a `-1` channel filter applies to every channel | `thirdparty/mts-esp/libMTSMaster.h:46-48`: "Supply -1 for the midichannel argument if the note should be ignored on all MIDI channels"; multi-channel functions are "as above, but take the MIDI channel as an extra parameter" (`:81-85`) |
| The client half is compiled and shipped, but uncalled in-tree | `thirdparty/mts-esp/README.md:62-70`; `src/core/CMakeLists.txt:867-868` registers both translation units; no `MTS_ShouldFilterNote` / `MTS_FrequencyToNote` use outside the library (fff grep this session) |
| No second copy of the client in the tree | fff grep `shouldFilterNote`: only `thirdparty/mts-esp/libMTSClient.cpp:413` (base) |

## The fix

`thirdparty/mts-esp/libMTSClient.cpp` only, three sites, no signature or ABI
change:

- `:424-429` - the general query runs first on both paths (`if (...) return true;`),
  then the multi-channel branch, then `return false;` (was: multi-channel branch
  `return ...`, `else` general query).
- `:470-484` - one loop body that skips a note for EITHER filter set (was: one
  condition per branch).
- `:552-565` - the pair-walking overload skips a (channel, note) pair for either
  set; the general query is asked for that pair's own channel, which is how the
  `-1` filter reaches it.

The added work per query is a function-pointer call into the master's filter
table: no allocation, no lock, no logging, no Qt, no I/O. When the installed
libMTS already folds the general table into its multi-channel answer, the added
query returns the same value, so behaviour there is unchanged; when it does not,
the filter the master documented is honoured.

## Test matrix

`tests/src/core/SessionTuningTest.cpp` (the area's existing MTS-ESP test) gains
ten slots. The client's master table has internal linkage and this box has no
`libMTS.so`, so the file compiles the client itself with its exports renamed -
the same idiom, and for the same duplicate-symbol reason, as
`tests/src/core/AafImportTest.cpp:66` - and installs a fake master through an
RAII scope that restores the real callbacks (`SessionTuningTest.cpp:340-451`).

| Path | Coverage |
| --- | --- |
| The finding's case (all-channel filter, multi-channel tuning on) | `localMtsAllChannelFilterSurvivesMultiChannelTuning` (fails before the fix) |
| Per-channel general filter under multi-channel tuning | `localMtsChannelFilterSurvivesMultiChannelTuning` (fails before the fix) |
| Multi-channel filter still applies beside the general one | `localMtsMultiChannelFilterStillApplies` |
| No filter at all | `localMtsUnfilteredNoteIsAllowed` |
| General filter without multi-channel tuning (unchanged path) | `localMtsAllChannelFilterAppliesWithoutMultiChannelTuning` |
| Frequency-to-note, multi-channel branch | `localMtsFrequencyToNoteSkipsAllChannelFilteredNote` (fails before the fix), `localMtsFrequencyToNoteSkipsMultiChannelFilteredNote` |
| Frequency-to-note reporting the channel | `localMtsFrequencyToNoteAndChannelSkipsAllChannelFilteredNote` (fails before the fix) |
| Frequency-to-note, general branch and unknown channel (-1) | `localMtsFrequencyToNoteSkipsAllChannelFilteredNoteWithoutMultiChannelTuning`, `localMtsFrequencyToNoteSkipsFilteredNoteWhenChannelIsUnknown` |
| Determinism | No clock, no sleep, no thread, no race: the master answers from fixed tables installed per slot; the tie-break in the search is deterministic (notes 59/61 equidistant, `freq < fmid` false -> 61) |
| Audio thread | These are query functions, not render code; the change adds no allocation, free, lock, wait or log (see above) |
| Platforms | Plain C++17/C++20 code inside the client's existing `#if` structure; the test uses only QtTest and `std::pow`, Qt 5 and 6 compatible, no POSIX-only API |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-143.r1/logs/`.
Each EXIT value is the last line of its log (or the noted line of `patch-ops.log`).

| Command | Log | EXIT |
| --- | --- | --- |
| `{ cmake --build build --target zene SessionTuningTest -j4; echo EXIT=$?; }` (before any change) | build-3-baseline.log | 0 |
| `{ cmake --build build --target SessionTuningTest -j4; echo EXIT=$?; }` (test added, fix NOT applied) | build-4-red.log | 0 |
| `{ ./SessionTuningTest localMtsAllChannelFilterSurvivesMultiChannelTuning localMtsChannelFilterSurvivesMultiChannelTuning localMtsFrequencyToNoteSkipsAllChannelFilteredNote localMtsFrequencyToNoteAndChannelSkipsAllChannelFilteredNote; echo EXIT=$?; }` (no fix) | test-1-red-slots.log | **4** (4 failed, 2 passed) |
| `{ cmake --build build --target zene SessionTuningTest -j4; echo EXIT=$?; }` (fix applied) | build-5-green.log | 0 |
| same four-slot run, with the fix | test-2-green-slots.log | **0** (6 passed) |
| `{ cd build/tests && ctest -R '^SessionTuningTest$' --output-on-failure; echo EXIT=$?; }` | test-3-green-ctest.log | 0 (100% tests passed out of 1) |
| `{ ./SessionTuningTest; echo EXIT=$?; }` (whole suite) | test-4-green-full.log | 0 (39 passed, 0 failed) |
| `{ git diff -- thirdparty/mts-esp/libMTSClient.cpp > .../fix.patch && git apply -R .../fix.patch; echo EXIT=$?; }` | patch-ops.log, first EXIT | 0 |
| `{ cmake --build build --target zene SessionTuningTest -j4; echo EXIT=$?; }` (fix reverted) | build-6-reversed.log | 0 |
| same four-slot run, fix reverted | test-5-reversed-slots.log | **4** (4 failed) |
| `{ git apply .../fix.patch; echo EXIT=$?; }` | patch-ops.log, second EXIT | 0 |
| `{ cmake --build build --target zene SessionTuningTest -j4; echo EXIT=$?; }` (fix restored) | build-7-restored.log | 0 |
| `{ ./SessionTuningTest; echo EXIT=$?; }` (restored) | test-6-restored-full.log | 0 (39 passed) |
| `{ cd build/tests && ctest -R '^SessionTuningTest$' --output-on-failure; echo EXIT=$?; }` (restored) | test-7-restored-ctest.log | 0 |
| `{ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>; echo EXIT=$?; }` | feature-check-1.log | 0 (`RESULT: PASS`, 8 rows PASS) |
| `{ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-143; echo EXIT=$?; }` | submit-check-1.log | 0 (`RESULT: PASS - submit`, no FAIL) |
| `{ cmake -S . -B build; echo EXIT=$?; }` (why a new ctest target was not used) | build-2-configure.log | 97 (`bunny-guard: configuring is the parent's job`) |

The failing slot output, verbatim from `test-5-reversed-slots.log`:

```
FAIL!  : SessionTuningTest::localMtsAllChannelFilterSurvivesMultiChannelTuning() 'localMtsShouldFilterNote(&client, 60, 0)' returned FALSE. ()
FAIL!  : SessionTuningTest::localMtsFrequencyToNoteSkipsAllChannelFilteredNote() Compared values are not the same
   Actual   (static_cast<int>(localMtsFrequencyToNote(&client, master.multiChannelFrequency(60, 0), 0))): 60
   Expected (61)                                                                                        : 61
Totals: 2 passed, 4 failed, 0 skipped, 0 blacklisted, 492ms
EXIT=4
```

## Self-check

1. **Fails without the fix, passes with it.** `git apply -R fix.patch` (product
   hunk only) -> rebuild EXIT 0 -> four slots EXIT **4**, four `FAIL!` lines in
   test-5-reversed-slots.log; `git apply fix.patch` -> rebuild EXIT 0 -> EXIT
   **0**, 39/39 slots in test-6-restored-full.log. The reversed run fails on
   assertions, not on a build error (build-6-reversed.log EXIT 0).
2. **Deterministic.** No sleeps, threads, clocks or wall time. The master is a
   fixed table set installed by `FakeMtsMaster` (`SessionTuningTest.cpp:340-451`)
   for each slot and restored afterwards; the two RED slots differ only in the
   code under test (60 vs the expected neighbour 61).3. **At the cause and complete.** All three query paths in the client were
   changed together (`shouldFilterNote`, `freqToNote(double, signed char)` and
   `freqToNote(double, signed char*)`); their only callers are the exported
   `MTS_ShouldFilterNote`, `MTS_FrequencyToNote`, `MTS_FrequencyToNoteAndChannel`
   and the pointer overload's own fallback into the channel overload, so no
   caller was left on the old rule. fff grep found no other `shouldFilterNote`
   or `freqToNote` in the tree and no second copy of the client.
4. **No collateral damage.** No project data or file format is touched: the
   change is inside a query function. The unchanged paths are held by
   `localMtsAllChannelFilterAppliesWithoutMultiChannelTuning`,
   `localMtsFrequencyToNoteSkipsAllChannelFilteredNoteWithoutMultiChannelTuning`,
   `localMtsFrequencyToNoteSkipsFilteredNoteWhenChannelIsUnknown`,
   `localMtsFrequencyToNoteSkipsMultiChannelFilteredNote` and
   `localMtsUnfilteredNoteIsAllowed`, and the pre-existing 29 slots
   (`localMtsParseIgnoresNull*`, `localMtsFrequencyToNoteMapsNanToFallback`,
   the command/inverse slots) still pass in test-6-restored-full.log. No limit
   or check was added that another caller could exceed.
5. **Not ALREADY-FIXED / FALSE-POSITIVE.** Base `:424-430` returned only the
   multi-channel answer, and the reverted-product run returned `false` /
   note 60. The master contract (`libMTSMaster.h:46-48`) is what makes that
   wrong rather than intended.
6. **Realtime, undo, commands.** No call command was added; `ControlCommands*`,
   the reversibility tables and `commands_snapshot.json` are untouched. Undo is
   not involved. The changed code is a query called from a plugin/host thread;
   it adds one function-pointer call and allocates, frees, locks, waits and logs
   nothing.
7. **Registration and gates.** No new file was added (`fork-sources` and
   `all-sources-reproduce` PASS unchanged); `thirdparty/mts-esp/libMTSClient.cpp`
   is already declared in `tests/upstream-modifications.txt:1127` as fork-ADDED
   vendoring, and the gate prints no undeclared change. feature-check-1.log:
   8 PASS rows, `RESULT: PASS`, EXIT 0; submit-check-1.log: `RESULT: PASS -
   submit`, EXIT 0.
8. **What was not measured, said plainly.** No `libMTS.so` is installed on this
   box (`ls /usr/local/lib/libMTS*` -> no matches this session), so the client's
   online paths were driven by the fake master only; whether a real libMTS
   already folds the general filter into its multi-channel answer is unverified
   here. The fix is safe either way: if it does, the added query reports the
   same fact and the OR changes nothing. Only `SessionTuningTest` and the gates
   were run; the wider ctest suite was not.

## Why the test compiles the client instead of adding a target

This lane's build tree cannot be reconfigured (`build-2-configure.log`:
`bunny-guard: configuring is the parent's job`, EXIT 97), so a new ctest target
cannot be registered or built here. The regression therefore lives in the
existing `SessionTuningTest` target and reaches the client's internal master
table by compiling the same source file with its exports renamed, which is the
repo's existing idiom for exactly this (`tests/src/core/AafImportTest.cpp:66`,
whose file is in lmmsobjs too). It is the same source file, same compiler, and
it goes red and green with the product hunk.

## Other findings

- `thirdparty/mts-esp/README.md:49-58` still claims each vendored file's git blob
  equals upstream's. That stopped being true when clusters new-p9-253,
  new-p10-192, 3205 and this one changed `libMTSClient.cpp`; the README should
  say "vendored, locally patched (see upstream-modifications.txt)".
- `thirdparty/mts-esp/libMTSClient.cpp:238` (`MTSClient`'s constructor) fills
  `globalMultichannelTunings[i][j].freq = localFreqs[i];` - the note index is
  ignored (should be `localFreqs[j]`). Harmless today because every entry is
  overwritten on use, and it is outside this finding, so it is left alone.
- Upstream `main` still carries the same one-filter-set logic; this fix remains
  a local divergence and is worth sending upstream.
