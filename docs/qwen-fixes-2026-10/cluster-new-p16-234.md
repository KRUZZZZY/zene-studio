FIXED

# Cluster new-p16-234 — Export refuses an invalid global tempo that the map makes irrelevant

**Verdict:** FIXED (the finding is REAL). The writer validated `globalTempo` unconditionally, although
the export reads it from one place only: the tick-0 seed, which is built only when the map carries no
tempo at tick 0. An active map with a tempo event at tick 0 made the argument unused, and the writer
still refused the whole export with "the global tempo %1 bpm is outside the %2..%3 bpm this engine
holds … nothing was exported".

## Evidence that it is real (before the fix)

- `src/core/SmfInterchange.cpp:371` `globalSeedRepresentable()` — the check was
  `if (globalTempo < TempoMapMinTempo || globalTempo > TempoMapMaxTempo)` at `:368` in this branch's base
  (the finding's 367, drifted by one), with no condition on whether the seed would carry the value. One
  call site: `src/core/SmfInterchange.cpp:471` in `writeConductorTrack`.
- `src/core/SmfInterchange.cpp:181` — the ONLY read of `globalTempo` in the whole writer:
  `if (needTempo) { seed.tempo = map.tempoAtTick(0, globalTempo); }`.
  `needTempo` is `!hasTempoAtZero` (`:421-430`), and `hasTempoAtZero` is true exactly when the exported
  list has a tempo half at tick 0. So with an active map that names its own tempo at tick 0 the
  argument is never read.
- `src/core/SmfInterchange.cpp:356-358` `globalTimeSignatureExportable()` — the metre half of the same
  seed already returns `true` when `!needsGlobalTimeSignature(map)` (i.e. when the map carries a metre
  at tick 0, the global metre is not validated). The tempo half had no such guard: one seed, two
  halves, two different rules.
- `include/SmfInterchange.h:233-235` — the documented contract: `globalTempo` and `globalSignature`
  "are the values the timeline obeys OUTSIDE the map, **needed for the tick-0 seed**". A value the seed
  does not carry is not the file's business.
- The single caller is `src/core/ControlCommandsInterchange.cpp:253` (`interchange.smf_export`,
  `globalTempo(song)`); the defect is at the API boundary, reachable from the command with a map that
  carries its own tick-0 tempo.

## The fix

- `src/core/SmfInterchange.cpp:336-343` — new `needsGlobalTempo(map)`, the exact mirror of
  `needsGlobalTimeSignature(map)` (`:345-352`): the seed needs the caller's global tempo only when the
  map is off or has no tempo at tick 0.
- `src/core/SmfInterchange.cpp:373-379` — the range check now runs only when `needsGlobalTempo(map)`;
  the message, and the refusal whenever the value IS carried, are unchanged.
- No header change, no new command, no new file, nothing on the audio thread, no persistence change.
  In-range values behave exactly as before; out-of-range values are still refused on every path where
  the seed carries them.

## Regression test

`tests/src/core/SmfInterchangeTest.cpp:534` `anUnusedGlobalTempoIsNotValidated()`:

- normal path: an active map with tempo 140 + 4/4 at tick 0, exported with `globalTempo` 0, -120 and
  `TempoMapMaxTempo + 1` and a global metre of 3/3 — every call must succeed, and the file must read
  back as one tick-0 event with tempo 140 and 4/4 (the map's values, not the arguments);
- failure path (the guard still holds where the seed DOES carry the value): an active map whose first
  event is at tick 200 is still refused with `TempoMapMaxTempo + 1`, `error` set and no file;
- reconfiguration path: the same tick-0 map switched inactive (the timeline no longer obeys it, so the
  global tempo becomes the seed) is still refused with tempo 0, no file left behind.

No wall-clock timing, sleeps or threads: the writer is synchronous, the values are injected, the
files live in the test's `QTemporaryDir`.

Registration: `tests/upstream-modifications.txt` — one added line for
`tests/src/core/SmfInterchangeTest.cpp` (the file already has three entries from earlier clusters).
`src/core/SmfInterchange.cpp` is already listed in `tests/fork-sources.txt:2301`. No new file, so
neither list gains a path.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-234.r1/logs` (referred to as `$L`).
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-234`.

| Step | Exact command | Log | Exit |
|---|---|---|---:|
| Build, test added, product code still old | `cmake --build build --target SmfInterchangeTest -j 4 > $L/build-1.log 2>&1` | build-1 | 0 |
| **RED** (no product change) | `cd build/tests && ctest -R '^SmfInterchangeTest$' --output-on-failure > $L/test-1.log 2>&1` | test-1 | **8** |
| Build with the fix | `cmake --build build --target zene SmfInterchangeTest SmfInterchangeRoundTripTest -j 4 > $L/build-2.log 2>&1` | build-2 | 0 |
| **GREEN** | `cd build/tests && ctest -R '^SmfInterchange(Test\|RoundTripTest)$' --output-on-failure > $L/test-2.log 2>&1` | test-2 | **0** |
| Reverse the product patch (4b) | `git diff -- src/core/SmfInterchange.cpp > $L/fix.patch` then `git apply -R $L/fix.patch` | fix.patch | 0 / 0 |
| Build, reversed | `cmake --build build --target zene SmfInterchangeTest SmfInterchangeRoundTripTest -j 4 > $L/build-3.log 2>&1` | build-3 | 0 |
| **RED, reversed** | `cd build/tests && ctest -R '^SmfInterchange(Test\|RoundTripTest)$' --output-on-failure > $L/test-3.log 2>&1` | test-3 | **8** |
| Restore the patch | `git apply $L/fix.patch` | — | 0 |
| Build, restored | `cmake --build build --target zene SmfInterchangeTest SmfInterchangeRoundTripTest -j 4 > $L/build-4.log 2>&1` | build-4 | 0 |
| **GREEN, restored** | `cd build/tests && ctest -R '^SmfInterchange(Test\|RoundTripTest)$' --output-on-failure > $L/test-4.log 2>&1` | test-4 | **0** |
| Family, first attempt | `cd build/tests && ctest -R 'SmfInterchange\|MidiExportTest\|TempoMapTest\|TempoMapPersistenceTest' … > $L/test-5.log` | test-5 | 8 — `MidiExportTest`, `TempoMapTest`, `TempoMapPersistenceTest` were **Not Run**: their targets were not built in this tree (not a code failure) |
| Build the rest of the family | `cmake --build build --target MidiExportTest TempoMapTest TempoMapPersistenceTest -j 4 > $L/build-5.log 2>&1` | build-5 | 0 |
| **Family GREEN** | `cd build/tests && ctest -R 'SmfInterchange\|MidiExportTest\|TempoMapTest\|TempoMapPersistenceTest' --output-on-failure > $L/test-6.log 2>&1` | test-6 | **0** (5/5 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1` | gate-1 | **0**, `RESULT: PASS` |

The failure text the RED runs print (from `test-1.log` / `test-3.log`):

```
FAIL!  : SmfInterchangeTest::anUnusedGlobalTempoIsNotValidated() 'interchange::writeConductorTrack(file, ownAtZero, tempo, TempoMapTimeSignature{3, 3}, nullptr, &error)' returned FALSE. (global tempo 0 was refused although the map carries its own at tick 0: the global tempo 0 bpm is outside the 10..999 bpm this engine holds, so the tick-0 seed has no value the file can carry; nothing was exported)
Totals: 14 passed, 1 failed, 0 skipped, 0 blacklisted, 650ms
```

That is the reproduction: the export is refused for a value the writer never reads.

Gate table (`gate-1.log`, all rows PASS):

```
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

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** Reverted:
   `build-3` EXIT=0, `ctest` `test-3.log` EXIT=**8** (`FAIL! : anUnusedGlobalTempoIsNotValidated()`
   — full text above). Restored: `build-4` EXIT=0, `ctest` `test-4.log` EXIT=**0**. Independently, the
   first run (`test-1.log`, test added, product code never touched) was also EXIT=**8**.
2. **The test is deterministic.** No timing, sleeps, threads or races: `writeConductorTrack` is a
   synchronous writer, the inputs are injected values (a hand-built `TempoMap` with one tick-0 event,
   `globalTempo` in {0, -120, 1000}, `TempoMapTimeSignature{3, 3}`), and the output goes to a
   `QTemporaryDir` owned by the test. The seam is the function's own arguments — no clock, no file
   watcher, no signal.
3. **Fix at the cause, callers and siblings checked.** `globalSeedRepresentable` is the one place the
   export validated the global tempo (`src/core/SmfInterchange.cpp:371`), with one call site
   (`:471`). `writeConductorTrack` has one product caller,
   `src/core/ControlCommandsInterchange.cpp:253` (`interchange.smf_export`), which passes
   `globalTempo(song)`; nothing there assumes an unconditional refusal, and the result object still
   reports `global_tempo`, unchanged. The sibling half of the same seed, `globalTimeSignatureExportable`
   (`:356`), already skipped validation when the map carries the metre — the new `needsGlobalTempo`
   (`:338`) is its exact mirror, so both halves of one seed now follow one rule. `exportEvents`
   (public, also used by `plugins/MidiExport/MidiExport.cpp:331`) never validated the argument and is
   untouched; `MidiExportTest` is in the family run and passes.
4. **No collateral damage.** The change relaxes one check and only where the value is unused: an
   in-range global tempo, every metre, and every out-of-range value the seed DOES carry (map starting
   after tick 0; map switched off) behave exactly as before, and the same test asserts the refusals
   still happen. No save/load format, no project data, no command schema and no default changed; no
   limit was added, so no other caller can be newly rejected. The writer's output for in-range inputs
   is byte-identical (`SmfInterchangeRoundTripTest` passes).
5. **Not ALREADY-FIXED / FALSE-POSITIVE.** The unconditional check was present in this worktree's
   `HEAD` (`src/core/SmfInterchange.cpp:368` before the change) and the RED run above shows it firing
   on this branch; nothing in `AGENTS.md`'s verified-facts list covers this, and the metre half shows
   the intended contract.

## Other findings

- Not fixed here (different behaviour, not this finding): `src/core/SmfInterchange.cpp` now holds two
  near-identical one-liner predicates (`needsGlobalTempo`, `needsGlobalTimeSignature`). They are three
  lines each and mirror each other on purpose; collapsing them would turn a one-line fix into a
  refactor of working code.
- Environment note for the next lane: `MidiExportTest`, `TempoMapTest` and `TempoMapPersistenceTest`
  are registered but were not built in this worktree, so a `ctest -R` that names them reports
  `Not Run` until their targets are built.
