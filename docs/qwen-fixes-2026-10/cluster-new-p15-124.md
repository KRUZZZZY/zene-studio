FIXED

# Cluster new-p15-124 - unsupported time-signature denominators are silently changed

**Verdict: FIXED.** `plugins/MidiExport/MidiFile.hpp` derived a time signature's exponent `dd`
by counting right shifts of the denominator, so a denominator that is not a power of two was
written as a DIFFERENT metre: `addTimeSignature(3, ...)` wrote `dd = 1`, which is 3/2 for a 3/3
session. The writer's single event entry point now refuses such an event, the same way it
already refuses a zero tempo (the accepted sibling fix, `docs/qwen-fixes-2026-10/cluster-new-p15-125.md`).

The finding's path and line were stale: the file is `plugins/MidiExport/MidiFile.hpp` (not
`.h`) and the exponent is computed at `:178-192`, not `:160`.

## The defect, with the code that shows it

- `plugins/MidiExport/MidiFile.hpp:178-192` (base): `case TIME_SIG:` computed the exponent with
  `for (uint32_t d = denominator; d > 1; d >>= 1) { power++; }` and wrote it as `dd`. That is
  exact only for a nonzero power of two: 3 gives 1 (3/2), 5 and 6 give 2 (5/4, 6/4), 0 gives 0
  (x/1). Nothing refused or reported it.
- The value is reachable: `include/MeterModel.h:37` exposes `setDenominator` over an
  `IntModel(4, 1, 32)` (`src/core/MeterModel.cpp:33-34`), so a project can hold 3/3 (a
  hand-edited `<timesig_denominator>3</timesig_denominator>` loaded through
  `MeterModel::loadSettings`, `src/core/MeterModel.cpp:65-70`, or automation). `MidiExport`'s
  conductor writer passes that global metre into `interchange::exportEvents`
  (`plugins/MidiExport/MidiExport.cpp:324-338` at the base; `src/core/SmfInterchange.cpp:395`)
  and writes every event it returns with `addTimeSignature` (`MidiExport.cpp:335`).
  `exportEvents` performs no validation, and `MidiExport` is the only caller that skips
  `writeConductorTrack`'s `globalSeedRepresentable` guard (`src/core/SmfInterchange.cpp:362-400`,
  called at `:459`).
- The engine's own timetable refuses that value (`src/core/TempoMap.cpp:71-76`, `97-105`,
  `135-137`), so it can only arrive as the GLOBAL metre - which is exactly the path the export
  used.
- Reproduced on the tree with the product change reverted (`logs/test-12-red-4b-final.log`,
  EXIT=8): `unsupportedDenominatorsWriteNoMetreAtAll`, `supportedDenominatorsKeepTheirExactExponent`
  and `anUnsupportedGlobalMetreIsNotWrittenAsAnotherMetre` fail, the last with
  `"the global 3/3 was written as 3/2"`.

## The fix (one product file)

- `plugins/MidiExport/MidiFile.hpp:44-53`: `denominatorIsEncodable(int)` states the encoding
  rule exactly - `dd = log2(denominator)`, so a nonzero power of two (128 is the largest power
  of two the event's `uint8_t` denominator holds).
- `plugins/MidiExport/MidiFile.hpp:236-241`: `MIDITrack::addEvent` refuses a `TIME_SIG` event
  whose denominator has no exponent. `addEvent` is the one place every event enters a track, so
  `addTimeSignature` and a direct `addEvent` are both covered.
- `plugins/MidiExport/MidiFile.hpp:184-187`: the shift count keeps a comment naming the guard
  that now makes it exact.

## Callers and siblings

- The only caller of `addTimeSignature` is `plugins/MidiExport/MidiExport.cpp:335` (plus tests);
  every value it passes comes through `MIDITrack::addEvent`, so the guard covers it.
- The sibling writer `src/core/SmfInterchange.cpp:125-136` (`timeSignaturePayload`) has the same
  shift count, but everything it can receive is validated first: `writeConductorTrack`
  (`:457-462`) refuses through `globalSeedRepresentable` (`:362-400`) ->
  `TempoMap::validEvent` (`src/core/TempoMap.cpp:97-105`) -> `isSupportedTempoMapDenominator`
  (`include/TempoMap.h:56-60`), and map events are validated on `TempoMap::addEvent`
  (`src/core/TempoMap.cpp:135-137`) and on load (`:366-400`). It needs no change and stays
  consistent with this writer.

## What the export now does with an unencodable metre

The unsupported event is omitted, exactly as the writer already omits a zero tempo: the
conductor track carries the tempo events and no metre event, and the notes still export. The
alternative - the defect - is writing 3/2 for a 3/3 session, which no reader can tell from the
session's own metre. Refusing the whole export would need the command layer
(`src/core/ControlCommandsProjectLifecycle.cpp`) to name a third cause, and a command-file change
moves the `ControlCommandsSnapshot` canary; a bug fix must not do that, so the refusal was left
out deliberately (it was implemented, proven, then narrowed away - see the run's
`logs/revert-export-refusal.patch`). This is the only residual: a session that already holds a
metre this build cannot state exports without a metre event (readers assume 4/4) instead of with
a rounded one.

## Test matrix

The regression is `tests/src/core/MidiExportTimeSignatureTest.cpp`, a new executable
(`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`). It exists because
`tests/src/core/MidiExportTest.cpp` is at 494 of the 500-code-line cap (measured with
`tests/file-length-gate.sh`'s own counter).

| path | case | proves |
| --- | --- | --- |
| normal | `supportedDenominatorsKeepTheirExactExponent` | 3/4 -> dd 2, 7/8 -> dd 3, 9/32 -> dd 5, byte for byte, with their own delta times |
| normal | `aPowerOfTwoDenominatorStillExports` | end to end: a 6/8 session states `FF 58 04 06 03 18 08` |
| normal | `MidiExportTest::tempoMapChangesAreWrittenToTheConductorTrack` (existing) | a mid-song 3/4 is still written at tick 3840 |
| failure | `unsupportedDenominatorsWriteNoMetreAtAll` | 3/3, 5/6 and 0/0 write no metre event at all |
| failure | `anUnsupportedGlobalMetreIsNotWrittenAsAnotherMetre` | end to end via `project.export_midi`: a 3/3 session's file does not contain 3/2 |
| exhaustion / reconfiguration | the mixed track in `supportedDenominatorsKeepTheirExactExponent` | an unsupported metre between supported ones changes nothing: no reordering, no delta shift |
| exhaustion / reconfiguration | `aMapThatCarriesItsOwnMetreIsStillExported` | map active with 5/4 at tick 0 while the global value is 3/3: the map's 5/4 is written, the global one is not |
| audio thread | none of the changed code runs per period | the writer runs in the export filter and in tests; the added helper is a pure integer predicate (no allocation, lock, wait, I/O or log) |
| platforms | plain C++ / Qt (`QByteArray`, `QTemporaryDir`, `QTest`) | no Qt-6-only API, no POSIX-only path, no `std::filesystem`; nothing platform-specific added |

## Commands and EXIT codes

Every build and test below ran in `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-124`
(logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-124.r1/logs`).

| step | command | EXIT | log |
| --- | --- | --- | --- |
| baseline build | `cmake --build build --target MidiExportTest -j4` | 0 | `build-1-baseline.log` |
| baseline test | `cd build/tests && ctest -R MidiExportTest --output-on-failure` | 0 | `test-2-baseline-run.log` |
| RED build | `cmake --build build --target MidiExportTimeSignatureTest -j4` | 0 | `build-5-red-target.log` |
| RED run | `cd build/tests && ctest -R MidiExportTimeSignatureTest --output-on-failure` | 8 | `test-4-red.log` |
| GREEN build | `cmake --build build --target zene midiexport MidiExportTest MidiExportTimeSignatureTest -j4` | 0 | `build-10-final-green.log` |
| GREEN run | `cd build/tests && ctest -R MidiExport --output-on-failure` | 0 | `test-11-final-green.log` |
| 4b patch | `git diff -- plugins/MidiExport/MidiFile.hpp > .../logs/fix.patch` | 0 | (43-line patch) |
| 4b reverted | `git apply -R .../logs/fix.patch` | 0 | |
| 4b rebuild | `cmake --build build --target zene midiexport MidiExportTest MidiExportTimeSignatureTest -j4` | 0 | `build-11-red-4b-final.log` |
| 4b run (no fix) | `cd build/tests && ctest -R MidiExport --output-on-failure` | **8** | `test-12-red-4b-final.log` (3 failures) |
| 4b restore | `git apply .../logs/fix.patch` | 0 | |
| 4b rebuild | `cmake --build build --target zene midiexport MidiExportTest MidiExportTimeSignatureTest -j4` | 0 | `build-12-green-4b-final.log` |
| 4b run (fix) | `cd build/tests && ctest -R MidiExport --output-on-failure` | **0** | `test-13-green-4b-final.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-4-final.log` (7 changed files, the divergence-ledger entry included) |
| command family | `cd build/tests && ctest -R "ControlSuccessPathsTest|ControlTempoMapCommandsTest"` | 8 | `test-8-command-family.log` - 3 pre-existing template-directory failures, see Other findings |
| command family | `cd build/tests && ctest -R "ControlSuccessPathsTest|ControlProjectEvents|ControlTempoMap"` | 8 | `test-7-command-family.log` - `ControlTempoMapPersistence` and `ControlProjectEvents` pass |

Gates, unpiped exit 0:

```
feature-check kads-new-p15-124 (base 34b5e30a2, 7 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Reverted:
  `git apply -R .../logs/fix.patch` (EXIT=0), rebuild (EXIT=0), `ctest -R MidiExport` -> EXIT=8
  with `unsupportedDenominatorsWriteNoMetreAtAll`, `supportedDenominatorsKeepTheirExactExponent`
  and `anUnsupportedGlobalMetreIsNotWrittenAsAnotherMetre` failing. Restored:
  `git apply .../logs/fix.patch` (EXIT=0), rebuild (EXIT=0), `ctest -R MidiExport` -> EXIT=0.
  Logs: `test-12-red-4b-final.log`, `test-13-green-4b-final.log`.
- **The test is deterministic.** No wall-clock timing, sleeps, threads or races: it compares the
  writer's byte output against exact byte vectors, and the end-to-end case sets fixed model
  values (3/3, 6/8, a 5/4 map event at tick 0) and exports into a `QTemporaryDir` path. The only
  external input is the exporter's own file, read back after the command returns.
- **The fix is at the cause and complete.** `MIDITrack::addEvent` is the single entry point for
  events (`plugins/MidiExport/MidiFile.hpp:232-244`), covering `addTimeSignature` and direct
  `addEvent`; the only product caller is `MidiExport.cpp:335`. The sibling writer
  (`src/core/SmfInterchange.cpp:125-136`) was checked and is guarded upstream by
  `globalSeedRepresentable` + `TempoMap::validEvent` (lines above), so it stays consistent and
  unchanged.
- **No collateral damage.** Every power of two keeps the exact exponent and delta it had
  (`supportedDenominatorsKeepTheirExactExponent`, plus the existing
  `MidiExportTest::tempoMapChangesAreWrittenToTheConductorTrack`, both green); the check accepts
  1, 2, 4, 8, 16, 32, 64 and 128, a superset of the engine's own 1..32
  (`include/TempoMap.h:56-60`), so it rejects no value the product can legitimately hold; a map
  that carries its own metre at tick 0 still exports (`aMapThatCarriesItsOwnMetreIsStillExported`);
  `TempoMap::loadSettings` and the project format are untouched, so old projects load and render
  as before.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED.
- **Sibling commands in command files changed:** none - no `ControlCommands*`,
  `ControlReversibilityTable` or `ControlRegistry` file changed, so the commands snapshot canary
  does not move and no command's reversibility class changed.
- **Undo / realtime:** no command, undo step or per-period code touched; the export filter and
  the header-only writer run on the control thread, and the added code is one integer predicate
  plus one early return.
- **Portability (Qt 5.15 / MSVC / macOS):** the test uses `QByteArray`, `QFile`, `QTemporaryDir`,
  `QJsonObject` and `QTest` only; the product change is plain C++ integer arithmetic.

## Other findings

- `ControlSuccessPathsTest` fails 3 cases on this host, unrelated to this change:
  `controller.template_save` cannot write under `/home/kruzzzzy/Documents/Zene Studio/presets/...`
  and two `QDir().mkpath(...)` calls fail for the same reason - `/home/kruzzzzy/Documents` is not
  writable in this sandbox. Its MIDI-export cases pass (`test-8-command-family.log`).
- `src/core/SmfInterchange.cpp:125-136` shares the shift-count shape with the code fixed here. It
  is guarded by its callers today; a future direct caller of `timeSignaturePayload` would bypass
  that guard. Not changed here (out of the finding's scope).
- The exporter's conductor track states no metre when the session's metre has no encoding (see
  "What the export now does"). Naming that condition in the command's refusal text would change
  `src/core/ControlCommandsProjectLifecycle.cpp`, which moves the commands snapshot canary; the
  fix stays in the writer instead.
