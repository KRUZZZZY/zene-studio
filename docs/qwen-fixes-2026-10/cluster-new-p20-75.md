FIXED

new-p20-75: Exported MIDI ticks wrap for long positions

Decision: REAL. The exporter scaled an event's tick with an unchecked 32-bit multiply, and it can be
reached with a plain command: `transport.tempo_map_add` accepts a tick up to 0x7fffffff
(`src/core/ControlVocabulary.cpp:117-120` `tickProperty()` = 0..0x7fffffff, used at
`src/core/ControlCommandsTransportMap.cpp:316`; `TempoMap::validEvent` only refuses a NEGATIVE tick,
`src/core/TempoMap.cpp:97-104`). A tempo event at LMMS tick 500,000,000 is therefore a supported
command argument, and the export wrote it at 500,000,000 × 10 = 5,000,000,000 mod 2^32 = file tick
705,032,704. The reading under test is `MidiExportTest::aPositionABinaryFileTickCannotCarryIsRefused`
below: before the fix the command reported SUCCESS for that session (`!wrapped.ok` returned FALSE).

## Evidence (the code before the fix, `git show HEAD:` line numbers)

- `plugins/MidiExport/MidiExport.cpp:334` (before): `const uint32_t tick = uint32_t(event.tick) *
  interchange::SmfTicksPerLmmsTick;` — the conductor track's tempo and metre events. The multiply
  is 32-bit; every position from LMMS tick 429,496,730 up wraps to an earlier file tick.
- `plugins/MidiExport/MidiExport.cpp:347-349` (before): `constexpr uint32_t scale = ...;
  mtrack.addNoteTicks(note.pitch, note.volume, uint32_t(note.time) * scale,
  uint32_t(note.time + note.duration) * scale);` — the same wrap for note-on and note-off, and
  `note.time + note.duration` is also computed as a signed `int`, which overflows on its own near
  `INT_MAX`.
- `plugins/MidiExport/MidiFile.hpp:286` (before): `writeEventsToBuffer` turned a tick into a delta
  and handed it to `writeVarLength` (`:48`) with no width check, so a delta above 0x0FFFFFFF was
  written as a FIVE-byte quantity — not a delta time at all — and every event after it misparses.
- The note side is bounded tighter than the conductor side today: `Note::loadSettings` clamps a
  note's position to `[0, MaxSongLength - 1]` (`src/core/Note.cpp:645-651`) and
  `MaxSongLength = 9999 * DefaultTicksPerBar = 1,919,808` (`include/Song.h:81`). The checked
  conversion covers it anyway, at the one place both the notes and the map are converted.
- The sibling writer was already fixed for exactly this class on this branch: `appendDelta`
  (`src/core/SmfInterchange.cpp:212-240`) walks in `qint64` and refuses a position past
  `SmfMaxFileTicks` and a gap past `SmfMaxDeltaTicks`. `plugins/MidiExport` did not use it, and kept
  its own wrapping conversion.

## Fix (at the cause, one conversion for both call sites)

- `plugins/MidiExport/MidiExport.cpp:334-342`: new file-local `toFileTicks(qint64, uint32_t*)` —
  64-bit multiply, `false` for a negative tick or a file tick past `interchange::SmfMaxFileTicks`
  (0xFFFFFFFF, the reader's own bound), narrow only after the check. 429,496,729 LMMS ticks is the
  last writable position.
- `plugins/MidiExport/MidiExport.cpp:345-362` `writeConductor` and `:366-379` `writeMidiClipToTrack`
  return `bool` and refuse at the first unrepresentable position; `note.time + note.duration` is
  summed in `qint64` before the scale. Declarations updated in
  `plugins/MidiExport/MidiExport.h:90-92` and `:99-101`.
- `plugins/MidiExport/MidiExport.cpp:115,162,268`: all three call sites (conductor track, the
  arranger-track notes, the pattern-store notes) clear `chunkOk` on refusal, so `tryExport` returns
  `ExportOutcome::Incomplete` — the caller removes the partial file and leaves the previous export
  at the target untouched. Nothing wrapped is written.
- `plugins/MidiExport/MidiFile.hpp:48`: `SmfMaxDeltaTicks = 0x0FFFFFFF` beside `SmfMaxChunkBody`;
  `:295-311` `writeEventsToBuffer` returns `bool`, refuses a gap wider than a delta time can say and
  appends nothing (it builds into a local buffer, so a refused track leaves the output untouched);
  `:320` `writeToBuffer` honours it. A five-byte quantity is no longer produced by either path.

## Regression tests (`tests/src/core/MidiExportTest.cpp`, the existing export test file)

- `MidiExportTest::aPositionABinaryFileTickCannotCarryIsRefused` (RED test,
  `tests/src/core/MidiExportTest.cpp:622`). A tempo event at LMMS
  tick 500,000,000 (32-bit wrap) and one at 30,000,000 (300,000,000 file ticks: inside 32 bits, past
  a four-byte delta) are each exported through `project.export_midi`; both must be refused, the
  target file's previous bytes must survive, and the temporary file must be gone (captured through
  the product's `control::setControlExportMidiTempPathHook` seam). It first exports a normal session
  and requires that to succeed, so the refusals cannot be "the filter did not load".
- `MidiExportTest::theWidestGapTheFormatCarriesIsWritten` (boundary companion,
  `tests/src/core/MidiExportTest.cpp:653`). The widest gap a
  delta time CAN say — LMMS tick 26,843,545 = 268,435,450 file ticks, five under 0x0FFFFFFF — is
  still written and parses back at exactly that tick with 90 bpm = 666,667 µs. It fails if the new
  bound is ever tightened into legitimate positions.

## Commands and results

All builds `-j4`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-75.r1/logs`. Every command below was run from
the worktree unless the row says `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test added, no product change) | `cmake --build build --target MidiExportTest -j4` | 0 | build-1-red.log |
| RED run | `ctest -R '^MidiExportTest$' --output-on-failure` (in build/tests) | 8 | test-1-red.log |
| GREEN build | `cmake --build build --target midiexport MidiExportTest -j4` | 0 | build-2-green.log |
| GREEN run | `ctest -R '^MidiExportTest$' --output-on-failure` (in build/tests) | 0 | test-2-green.log |
| Family build (header changed: every target that includes it) | `cmake --build build --target zene SmfInterchangeTest SmfInterchangeRoundTripTest -j4` | 0 | build-3-family.log |
| Family run, verbose | `ctest -R 'MidiExport\|SmfInterchange' -V` (in build/tests) | 0 | test-3-family.log |
| 4b: save the product patch | `git diff -- plugins/MidiExport/MidiExport.cpp plugins/MidiExport/MidiExport.h plugins/MidiExport/MidiFile.hpp > .../logs/fix.patch` | 0 | fix.patch (176 lines) |
| 4b: revert it | `git apply -R .../logs/fix.patch` | 0 | — |
| 4b: rebuild reverted | `cmake --build build --target midiexport MidiExportTest -j4` | 0 | build-4-reverted.log |
| 4b: run reverted (must FAIL) | `ctest -R '^MidiExportTest$' -V` (in build/tests) | 8 | test-4-reverted.log |
| 4b: reapply | `git apply .../logs/fix.patch` | 0 | — |
| 4b: rebuild reapplied | `cmake --build build --target midiexport MidiExportTest -j4` | 0 | build-5-reapplied.log |
| 4b: run reapplied (must PASS) | `ctest -R 'MidiExport\|SmfInterchange' -V` (in build/tests) | 0 | test-5-reapplied.log |
| Collateral build | `cmake --build build --target ControlSuccessPathsTest -j4` | 0 | build-6-collateral.log |
| Collateral run (environmental failures, see below) | `ctest -R '^ControlSuccessPathsTest$\|^ControlSuccessPaths$'` (in build/tests) | 8 | test-6-collateral.log, test-7-collateral-verbose.log |
| Gates | `FEATURE_CHECK_LOG_DIR=.../logs/gate-logs python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log |

4b in detail. With the product patch reverted, the same binary reports
`FAIL!  : MidiExportTest::aPositionABinaryFileTickCannotCarryIsRefused() '!wrapped.ok' returned
FALSE. (the export succeeded although an event is past the 32-bit file tick)` and
`0% tests passed, 1 tests failed out of 1` (EXIT 8). With the patch reapplied: `3/3` family tests
pass, `MidiExportTest` reports `Totals: 16 passed, 0 failed` (EXIT 0).

Gate table, verbatim:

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

`bash tests/file-length-gate.sh --check` was also run before the fix went in (EXIT 0,
gate-filelength-1.log): `MidiExportTest.cpp` stayed under the 500-code-line limit (499).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** EXIT 8 with the
  patch reverted (test-4-reverted.log, `aPositionABinaryFileTickCannotCarryIsRefused` at
  `MidiExportTest.cpp(638)`), EXIT 0 with it reapplied (test-5-reapplied.log, 3/3). The same pair was
  seen once more on the first pass: EXIT 8 before any product edit (test-1-red.log) and EXIT 0 after
  it (test-2-green.log).
- **The test is deterministic.** No clock, no sleep, no thread. The state is injected through the
  command surface (`transport.tempo_map_add` with fixed ticks 500,000,000 / 30,000,000 / 26,843,545)
  and the only seam used is the product's existing `control::setControlExportMidiTempPathHook`, which
  reports the temporary path the export chose; the file is read back by the test's own SMF parser.
  The one concurrency-sensitive assertion (the temporary file is gone) is made after the export call
  returns, on the control thread, with no other writer.
- **The fix is at the cause and complete.** The cause is one conversion, now one function
  (`toFileTicks`, `MidiExport.cpp:334-342`) used by both writers. Every caller was checked: all three
  call sites of `writeMidiClipToTrack`/`writeConductor` (`MidiExport.cpp:115,162,268`) clear
  `chunkOk`, so no path can write a wrapped tick; the declarations in `MidiExport.h` changed with
  their definitions, and every target that includes the header was rebuilt (`midiexport`,
  `MidiExportTest`, plus `zene`). The wider type was checked: `MidiFile::Event::time` is `uint32_t`,
  so the bound is that type's own ceiling and the narrowing comes after the check. The sibling
  `MTrack::addNote(double, double)` (`MidiFile.hpp:234`) narrows `time * 480` the same way but has no
  caller in the product (`grep` over `plugins/MidiExport/` finds only the definition) — listed under
  Other findings rather than changed.
- **No collateral damage.** Projects below LMMS tick 26,843,546 export byte-for-byte as before: the
  tempo-map test asserts exact ticks and tempo payloads, the dense-track test 6,000 notes and the
  exact last tick, the two-track and unset-channel tests the channels and ticks — all 16 cases pass.
  Nothing about project or preset loading changed (no `Song*`, `*Record*`, `*Undo*`, `*Transport*`,
  `Take*` or `AudioEngine*` file is touched; the only limit added is on the export path). The limits
  do not hit legitimate callers: the note path is already clamped to `MaxSongLength` = 1,919,808
  ticks (`Song.h:81`, `Note.cpp:645-651`), four orders of magnitude below the new bound, and the
  boundary companion test pins the widest gap the format really carries. The one behaviour that
  changes beside the wrap: a position between 26,843,546 and 429,496,729 LMMS ticks (77 to 1243
  hours into a 120 bpm session) used to be written as a five-byte delta no reader can parse and is
  now refused.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED. The `SmfInterchange`
  sibling was already fixed (commit `a2426a910`); this file was not, which is what the four 4b runs
  above show.

## Other findings

- `plugins/MidiExport/MidiFile.hpp:234` `MTrack::addNote(pitch, volume, double time, double
  duration)` still narrows `time * TICKSPERBEAT` to `uint32_t` with no bound. It has no caller in the
  product (only the definition matches `addNote(` under `plugins/MidiExport/`); the export uses
  `addNoteTicks` with checked integers. Left unchanged to keep this fix to one bug.
- `plugins/MidiExport/MidiFile.hpp:48-75` `writeVarLength` still accepts any `uint32_t` and would
  emit up to five bytes; after this change the exporter cannot hand it more than 0x0FFFFFFF, but the
  helper itself is unguarded.
- `ControlSuccessPathsTest` fails three cases in this sandbox for filesystem reasons unrelated to
  this change: `controller.template_save` cannot write under `~/Documents/Zene Studio/presets/...`
  and two `QDir().mkpath(...)` calls return false (test-7-collateral-verbose.log). Its two MIDI
  export cases pass, and the same log shows the `midiexport` plugin is not even loaded in that test
  (`Plugin not found`), so the plugin change cannot be the cause.
