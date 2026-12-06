ALREADY-FIXED

# Cluster 5368 — Inactive tempo map exports dormant changes

The finding is real: `exportEvents()` used to walk `map.all()` unconditionally,
so a `TempoMap` with `active() == false` still wrote its dormant tempo and metre
events into the SMF. On this branch the defect is already fixed by commit
`942cdc3c3c` ("fix(midi): an inactive tempo map exports only what the timeline
obeys"), which is an ancestor of `HEAD`, and that commit carried the regression
test. This session re-proved the test in both directions against the branch's
product code: it fails when the product hunk is reverted and passes with it.

## Evidence

- `src/core/SmfInterchange.cpp:405` — `if (map.active())` now guards the walk of
  the stored events; `:407` is the walk the finding names (`map.all()` →
  `eventFromMap`). Before `942cdc3c3c` line 407 ran unconditionally, which is the
  reported behaviour ("every stored map event is written even when inactive").
- `src/core/SmfInterchange.cpp:410-421` — with no stored events the tick-0 seed
  is the whole conductor track, and the seed is read from the map:
  `tickZeroSeed()` (`:175-190`) calls `map.tempoAtTick(0, globalTempo)` and
  `map.timeSignatureAtTick(0, globalSignature)`, which for an inactive map answer
  the caller's global values. So an inactive map exports the effective global
  tempo and metre, which is exactly the fix the finding asks for.
- `include/TempoMap.h:174-176` — the contract: "An inactive map answers the
  global tempo (and signature) for EVERY tick, whatever it holds."
  `src/core/SmfInterchange.cpp:338-343` (`needsGlobalTimeSignature`) already
  honoured `!map.active()` for the metre half, so the export path was
  inconsistent before the fix and is consistent now.
- `docs/SMF-INTERCHANGE.md:99-101` — the written contract: "Only what the
  timeline obeys is written. An INACTIVE tempo map exports just the tick-0 seed —
  the global tempo and metre — because its stored events are dormant and must not
  change the file."
- Callers and siblings. `exportEvents()` has exactly two callers:
  `src/core/SmfInterchange.cpp:462` (`writeConductorTrack`, itself called from
  `src/core/ControlCommandsInterchange.cpp:254`, the `interchange.smf_export`
  command) and `plugins/MidiExport/MidiExport.cpp:331` (`MidiExport::writeConductor`,
  File > Export MIDI). Both hand the live `song->tempoMap().map()` to
  `exportEvents()`, and the `active()` test lives inside `exportEvents()`, so both
  user paths get the fix and no second export path is left unfixed.
- Round trip is not broken by the guard: `src/core/SmfInterchange.cpp:534`
  (`mapFromEvents`) activates the map it builds — "A conductor track IS a tempo
  map: importing one and leaving the map switched off would import tempo changes
  the timeline does not obey" — so import → export keeps every event.
- Regression test: `tests/src/core/SmfInterchangeTest.cpp:611`
  `anInactiveMapExportsOnlyWhatTheTimelineObeys` (assertion that fails without the
  fix at `:632`). The same commit activated the pre-existing wide-gap fixture at
  `tests/src/core/SmfInterchangeTest.cpp:381`, because after the fix a dormant map
  no longer reaches the delta-width limit — that case always meant "an active map
  whose gap is too wide".

## Test matrix

- **Normal path:** a two-event map (tempo 140 + 4/4 at tick 0, tempo 90 at tick
  200) with `setActive(false)` exports one event, at tick 0, carrying the global
  120 bpm and the global metre; `writeConductorTrack` + `readConductorTrack` then
  produce a file with exactly one tempo event, value 120.
- **Control / reconfiguration:** the same test flips `setActive(true)` on the same
  map and gets both events back, with the second at tick 200 — the flag, not the
  data, decides what is exported.
- **Failure path:** an unrepresentable global tempo or metre is still refused
  before any byte is written (`aGlobalTempoTheEngineDoesNotHoldIsRefused`,
  `aGlobalTimeSignatureTheEngineDoesNotHoldIsRefused`,
  `aTickZeroSeedDoesNotExceedTempoMapCapacity` in the same test file, all passing
  in `test-1-green.log`, `test-3-green.log`, `test-4-family.log`).
- **Exhaustion path:** `src/core/SmfInterchange.cpp:464` still bounds the exported
  list by `TempoMap::MaxEvents`; an inactive map exports one event, so the guard
  cannot push a dormant map over the limit, and a full active map is still
  handled by `aTickZeroSeedDoesNotExceedTempoMapCapacity`.
- **Audio-thread constraint:** `exportEvents` is an export helper that ends in
  `QSaveFile`; it is not reachable from `process()`, `playImpl()` or any render
  path. This session adds no product code at all, so nothing new allocates,
  locks, waits or logs on the audio thread.
- **Supported platforms:** the test is a plain Qt Test using `QTemporaryDir` and
  `QFile` only — no POSIX-only API, no Qt-6-only API (the nearby symlink case
  already carries its own `Q_OS_UNIX` guard).

## Reproduction and proof (this session, logs in the run's log folder)

All commands were run in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5368`;
`$L` is `/home/kruzzzzy/.config/kads/zene/state/runs/5368.r1/logs`.

1. `cmake --build build --target SmfInterchangeTest -j4 > $L/build-1.log 2>&1` —
   EXIT=0.
2. `cd build/tests && ctest -R '^SmfInterchangeTest$' --output-on-failure > $L/test-1-green.log 2>&1` —
   EXIT=0, `1/1 Test #420: SmfInterchangeTest ... Passed`.

The fix is committed on this branch (`HEAD` is `3436a808b6`, and
`git merge-base HEAD 050/m0-train-53` is `3436a808b6` itself), so the RED state is
produced by taking the product half of `942cdc3c3c` back out of the working tree:

3. `git diff 942cdc3c3c^ 942cdc3c3c -- src/core/SmfInterchange.cpp > $L/fix.patch` —
   EXIT=0 (21 lines, the `if (map.active())` guard only);
   `git apply --check -R $L/fix.patch` — EXIT=0.
4. `git apply -R $L/fix.patch` — EXIT=0; `git status --short` →
   ` M src/core/SmfInterchange.cpp`, and the hunk is back to
   `for (const TempoMapEvent& source : map.all()) { ... }` with no guard.
5. `cmake --build build --target SmfInterchangeTest -j4 > $L/build-2-red.log 2>&1` —
   EXIT=0 (`Linking CXX executable SmfInterchangeTest`).
6. `cd build/tests && ctest -R '^SmfInterchangeTest$' --output-on-failure > $L/test-2-red.log 2>&1` —
   **EXIT=8**:
   ```
   FAIL!  : SmfInterchangeTest::anInactiveMapExportsOnlyWhatTheTimelineObeys() Compared values are not the same
      Actual   (static_cast<int>(obeyed.size())): 2
      Expected (1)                              : 1
      Loc: [../../tests/src/core/SmfInterchangeTest.cpp(632)]
   Totals: 13 passed, 1 failed, 0 skipped, 0 blacklisted, 550ms
   ```
   The dormant tick-200 event reached the exported list — the reported bug, and
   every other case in the file still passed, so the failure is the bug and not a
   broken fixture.
7. `git apply $L/fix.patch` (restore the fix) — EXIT=0, `git status --short` empty.
8. `cmake --build build --target SmfInterchangeTest -j4 > $L/build-3-green.log 2>&1` —
   EXIT=0.
9. `cd build/tests && ctest -R '^SmfInterchangeTest$' --output-on-failure > $L/test-3-green.log 2>&1` —
   EXIT=0, `1/1 Test #420: SmfInterchangeTest ... Passed`.

Family and gates:

10. `cmake --build build --target ControlTempoMapCommandsTest SmfInterchangeRoundTripTest MidiExportTest DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest TempoMapPersistenceTest TempoMapTest TempoMapPanelTest SmfNoteReadTest ControlTempoMapPersistence -j4 > $L/build-4-family.log 2>&1` —
    EXIT=2, and the only error is `make: *** No rule to make target
    'ControlTempoMapPersistence'. Stop.` — that name is a ctest entry (a scripted
    control test), not a make target. Every binary target linked first
    (`Built target SmfNoteReadTest` is the last one before the name error).
11. `cd build/tests && ctest -R 'Smf|TempoMap|Interchange|MidiExport|DawProject' --output-on-failure > $L/test-4-family.log 2>&1` —
    EXIT=0, `100% tests passed out of 11`: `ControlTempoMapCommandsTest`,
    `SmfInterchangeTest`, `SmfInterchangeRoundTripTest`, `MidiExportTest`,
    `DawProjectInterchangeRoundTripTest`, `DawProjectDeflateImportTest`,
    `TempoMapPersistenceTest`, `TempoMapTest`, `TempoMapPanelTest`,
    `SmfNoteReadTest`, `ControlTempoMapPersistence`.
12. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1` —
    EXIT=0, `RESULT: PASS`; all eight rows PASS (fork-sources,
    all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
    doc-figures, and complexity / file-length as "no new item in your files"),
    with 0 changed files (this report did not exist yet).
13. Re-run after this report was written:
    `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-2.log 2>&1` —
    EXIT=0, `feature-check kads-5368 (base 3436a808b, 1 changed files)`,
    `RESULT: PASS`, all eight rows PASS; complexity and file-length again
    "no new item in your files".

No product file is changed by this session: the commit that adds this report is
the only commit on the branch, and it touches only this file. Everything above
was run against the product code already at `HEAD`
(`src/core/SmfInterchange.cpp:405-408`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it.** Reverted: `fix.patch` reverse-applied (EXIT=0), `build-2-red.log`
  (EXIT=0), `test-2-red.log` — EXIT=8, `Actual 2` vs `Expected 1` at
  `tests/src/core/SmfInterchangeTest.cpp(632)`. Restored: `git apply fix.patch`
  (EXIT=0, clean tree), `build-3-green.log` (EXIT=0), `test-3-green.log` —
  EXIT=0.
- **The test is deterministic.** No wall-clock timing, sleeps, threads or
  external files: it builds a `TempoMap` in memory, calls `exportEvents()` twice
  (inactive, then active) and writes one file into a `QTemporaryDir`. The only
  inputs are the injected global tempo 120 and signature 4/4.
- **The fix is at the cause and complete.** The cause is "the exporter writes
  stored events without asking whether the timeline obeys them", and the guard
  sits inside `exportEvents()` (`src/core/SmfInterchange.cpp:405`), the single
  funnel both callers use (`writeConductorTrack` at `:462`, reached by the
  `interchange.smf_export` command at `src/core/ControlCommandsInterchange.cpp:254`,
  and `MidiExport::writeConductor` at `plugins/MidiExport/MidiExport.cpp:331`), so
  the command path, the GUI export path and any future caller are consistent. The
  metre half already asked the same question at `:338-343`; the two halves now
  agree. The import direction (`:534`) activates the map it builds, so a file
  read in is not silently emptied on the way out.
- **No collateral damage.** No product code changed in this session. The guard
  removes events only for an inactive map — the one case where the session does
  not play them — and leaves every active-map export byte-identical (the control
  half of the test asserts both events survive activation). Saved projects are
  untouched: `TempoMap::shouldPersist()` (`include/TempoMap.h:179-182`) still
  writes an inactive map's events into the project file, so disabling a map and
  re-enabling it later still recovers its events; only the exported SMF changes.
  The `TempoMap::MaxEvents` bound at `src/core/SmfInterchange.cpp:464` is not
  reached by an inactive map (one seed event), so no other caller hits a new limit.
  No undo step and no control command was added (no command files touched; the
  `ControlCommandsSnapshot` canary is unchanged).
- **Why ALREADY-FIXED.** `src/core/SmfInterchange.cpp:405` (`if (map.active())`)
  is exactly the fix the finding prescribes ("when the map is inactive, export
  only the effective global tempo and metre"), introduced by `942cdc3c3c`, an
  ancestor of `HEAD`; reverting only that hunk reproduces the reported failure
  (step 6 above).

## Other findings

- The queue still lists this cluster as `UNREPORTED` from the earlier run even
  though the fix and its test were committed: `docs/bunny-fixes-2026-10-05/midi/batch-03.md`
  carries that run's write-up, but no `docs/qwen-fixes-2026-10/cluster-5368.md`
  existed, so the report was never filed. This report is that missing record.
- `ControlTempoMapPersistence` is a ctest test with no make target; asking
  `cmake --build --target ControlTempoMapPersistence` fails with
  `No rule to make target` (see `build-4-family.log`, EXIT=2). Anyone reading that
  exit code as a regression should know the binary targets in the same command all
  built.
