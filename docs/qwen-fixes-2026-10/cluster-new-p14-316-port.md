FIXED

# Cluster new-p14-316-port — imported MIDI positions can exceed the engine's tick range

new-p14-316-port: FIXED

This is the port of the accepted lane `bugs/qwen-new-p14-316` (fix `f0db5e316d`, docs
`b3827e4371`/`a1deb0461a`/`88f3c75458`) onto the newest line. The finding is unchanged, and this
branch still had the defect: `readSmfNotes()` converted a file tick to 64 bits, pushed every closed
note, and reported success for a note at **12,884,901,840** LMMS ticks. The lane's fix and its
regression test are re-applied to the code as it is here; the sibling fix `new-p14-315` (format 2
files are refused) touched the same reader after the lane was cut, so the port carries that change
and the new test sits next to it.

## The finding and the evidence that it is REAL

Claim: imported MIDI positions can exceed the engine's tick range while the reader reports success.

- The reader's own contract is the engine's tick domain: "reads every note … into one list in LMMS'
  own tick domain" ([include/SmfNoteRead.h:26](../../include/SmfNoteRead.h#L26)), and that domain
  is `tick_t = std::int32_t` ([include/LmmsTypes.h:35](../../include/LmmsTypes.h#L35)).
- The conversion is 64-bit and unbounded ([src/core/SmfNoteRead.cpp:161-164](../../src/core/SmfNoteRead.cpp#L161)):
  `(fileTicks * 48 + division / 2) / division`. The note's `start`/`length` are `long long`
  ([include/SmfNoteRead.h:53-54](../../include/SmfNoteRead.h#L53)), and before this fix
  `TrackWalk::close()` pushed every closed note with no range test
  ([src/core/SmfNoteRead.cpp:168-179](../../src/core/SmfNoteRead.cpp#L168)).
- Measured this session, division 1 and a note-on delta of `0x0FFFFFFF` (the VLQ ceiling):
  `268435455 * 48 = 12,884,901,840` LMMS ticks, and the reader answered `ok`. The RED run below says
  it in the harness's own words: `a note starting at 12,884,901,840 LMMS ticks was read as a success`
  (`test-2-red.log`, EXIT 8).
- The sibling converter for the same domain already refuses that: `lmmsTickFor()`
  ([src/core/SmfInterchangeReader.cpp:504-520](../../src/core/SmfInterchangeReader.cpp#L504)) returns
  an error when the quotient passes `std::numeric_limits<tick_t>::max()` "rather than cast". The note
  reader was the one path into the tick domain that did not.
- The only product caller narrows with `static_cast<tick_t>` for both fields
  ([src/core/ControlCommandsClipImportFile.cpp:316](../../src/core/ControlCommandsClipImportFile.cpp#L316)).
  It is safe today only because of a different rule one function earlier — `prepareMidi()` refuses a
  file whose `endTick` passes the 9999-bar song limit `MaxSongLength`
  ([src/core/ControlCommandsClipImportFile.cpp:175](../../src/core/ControlCommandsClipImportFile.cpp#L175),
  [include/Song.h:81](../../include/Song.h#L81)). That is a song-length policy, not the tick-domain
  check the reader's contract promises, and its refusal blames the import ("runs to tick
  12884901840") rather than the file's own position.

Verdict: REAL, fixed at the cause in the reader.

## The fix

`src/core/SmfNoteRead.cpp`:

- `MaxLmmsTick = std::numeric_limits<tick_t>::max()` (`:49`), the sibling's rule, with `<limits>`
  included at `:32`.
- `TrackWalk` carries `rangeHit`/`rangeTick` (`:156-157`). `TrackWalk::close()` (`:168-179`) tests
  `note.start > MaxLmmsTick || note.start + note.length > MaxLmmsTick` (`:171`); a note outside the
  range sets the flag and the widest tick it reached instead of being pushed. Every note is closed
  exactly once — by its note-off or through `closeAll()` at its track's end — so one test covers
  both close paths.
- `readTrack()` (`:270-288`) reports the new `TrackResult::OverRange` (`:268`) from inside the event
  loop (`:281`, the note-off path) and after `closeAll()` (`:285`, the still-open path), and hands
  the offending tick back.
- `refusalOf()` (`:332-344`) builds the file's message — "track %1 reaches LMMS tick %2, past the %3
  ticks this engine holds a position at; the file was refused rather than read at a wrapped
  position" — and `readChunks()` calls it (`:361`). Extracting it keeps `readChunks()` below the CCN
  target instead of adding a second ternary.
- The header's refusal list now names the case ([include/SmfNoteRead.h:30-31](../../include/SmfNoteRead.h#L30)).

`start` cannot be negative (`tick` starts at 0 and every delta is a VLQ, so `lmmsTicks()` is
non-negative), so the upper bound alone is the complete test; the sibling checks both bounds only
because its argument type is unsigned.

### Callers and siblings checked

| Site | Decision |
| --- | --- |
| `ControlCommandsClipImportFile.cpp:167` (`prepareMidi`, the only product caller) | unchanged; a note past `tick_t` implies `endTick` past `MaxSongLength`, which `:175` already refused — so nothing this importer accepted before is refused now, and its `static_cast` at `:316` is now guaranteed in range rather than incidentally in range |
| `ControlCommandsClipImportFile.cpp:313-316` (`fillMidi`, the narrowing) | unchanged; the wider `long long` fields now provably fit `tick_t` |
| `SmfInterchangeReader.cpp:504-520` (`lmmsTickFor`, the sibling converter) | already refuses; checked, no change needed and none made |
| `SmfInterchange.cpp:216-218` (the writer) | refuses a tick past `SmfMaxFileTicks`; not on this reader's path, unchanged |
| `readSmfNotes()` callers | `ControlCommandsClipImportFile.cpp:167` and the two tests (`SmfNoteReadTest`, `ClipImportFileTest`); no other |

No GUI file, no control command, no undo or engine state and no audio-thread code is touched: the
reader is pure and runs on the control thread before anything in the session changes. The refusal
path allocates its message QString in `refusalOf()`, on the same control-thread path that the reader
already used for its other refusals; nothing was added to any render path. No command id was added
or changed, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched.

## Test matrix

| Path | What the test does | Result |
| --- | --- | --- |
| normal | the control case in the new slot: the same `0x0FFFFFFF` delta at division 480 is 26,843,546 LMMS ticks, inside the range, and reads exactly (`start` 26,843,546, `length` 1, `endTick` 26,843,547); the four older slots in the file still pass | passes before and after; pins that a file is not refused for being far into its own tick domain |
| failure (start past the range) | division 1, delta `0x0FFFFFFF`: start 12,884,901,840 → the file must be refused, with a reason, and hand back no notes. This is the note-off close path | FAILS without the fix (`test-2-red.log`, `test-9-red-proof.log`), passes with it |
| exhaustion (end past the range, still-open note) | division 1, start 2,147,483,616 (inside `int32`), note left open, end-of-track one file tick later → end 2,147,483,664 → refused. This is the `closeAll()` path, so the end is what refuses it | passes with the fix; with the fix reverted the run stops at the first case, so this one is proven by the fixed run only |
| reconfiguration | none: the reader has no config, clip, grid or device state; its only input is the bytes | n/a |
| audio thread | the reader is called from the `clip.import_file` handler (`prepareMidi`) and from tests; it holds no lock, starts no thread, and was not called from any render path before or after | n/a |
| platforms | `std::numeric_limits` (`<limits>`), `long long`, `tick_t` — Qt 5.15 / Qt 6 and MSVC all fine; no Qt-6-only API, no POSIX path, no `windows.h` name | n/a |

Determinism: the three files are fixed byte strings built in the test (`vlq()` + the file's `smf()`
helper); the outcome is read from the returned struct. No clock, no sleep, no thread, no file on
disk.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-316-port.r2/logs`.

| step | command | log | EXIT |
| --- | --- | --- | --- |
| RED build (test in, product unchanged) | `cmake --build build --target SmfNoteReadTest -- -j4` | `build-1-red.log` | 0 |
| RED test | `cd build/tests && ctest -R '^SmfNoteReadTest$' --output-on-failure` | `test-2-red.log` | **8** |
| GREEN build | `cmake --build build --target zene SmfNoteReadTest -- -j4` | `build-3-green.log` | 0 |
| GREEN test | `cd build/tests && ctest -R '^SmfNoteReadTest$' --output-on-failure` | `test-4-green.log` | 0 |
| family build | `cmake --build build --target ClipImportFileTest SmfInterchangeTest SmfInterchangeRoundTripTest -- -j4` | `build-5-family.log` | 0 |
| family test | `cd build/tests && ctest -R 'SmfNoteReadTest\|ClipImportFileTest\|SmfInterchange' --output-on-failure` | `test-6-family.log` | 0 (4/4) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 |

RED (`test-2-red.log`, EXIT 8) — only the new slot fails, the six other items pass:

```
FAIL!  : SmfNoteReadTest::aNotePastTheEnginesTickRangeIsRefused() '!past.ok' returned FALSE. (a note starting at 12,884,901,840 LMMS ticks was read as a success)
   Loc: [../../tests/src/core/SmfNoteReadTest.cpp(258)]
Totals: 6 passed, 1 failed, 0 skipped, 0 blacklisted, 18ms
```

GREEN (`test-4-green.log`, EXIT 0): `100% tests passed out of 1`. Family (`test-6-family.log`, EXIT
0): `100% tests passed out of 4` — `ClipImportFileTest`, `SmfInterchangeTest`,
`SmfInterchangeRoundTripTest`, `SmfNoteReadTest`.

`build-3-green.log` shows the header change rebuilt its dependants:
`Building CXX object src/CMakeFiles/lmmsobjs.dir/core/SmfNoteRead.cpp.o`,
`…/core/ControlCommandsClipImportFile.cpp.o`, `Linking CXX executable ../zene`.

### Step 4b — the test catches the bug

Run in this order; each log holds its own `EXIT=` line.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `git diff -- src/core/SmfNoteRead.cpp include/SmfNoteRead.h > <logs>/fix.patch` | `fix.patch` | 0 |
| 2 | `git apply -R <logs>/fix.patch` | `proof-revert-apply.log` | 0 |
| 3 | `cmake --build build --target zene SmfNoteReadTest -- -j4` | `build-8-reverted.log` | 0 |
| 4 | `cd build/tests && ctest -R '^SmfNoteReadTest$' --output-on-failure` | `test-9-red-proof.log` | **8** |
| 5 | `git apply <logs>/fix.patch` | `proof-apply.log` | 0 |
| 6 | `cmake --build build --target zene SmfNoteReadTest -- -j4` | `build-10-restored.log` | 0 |
| 7 | `cd build/tests && ctest -R '^SmfNoteReadTest$' --output-on-failure` | `test-11-green-proof.log` | 0 |

`build-8-reverted.log` shows the reverted source was really rebuilt
(`Building CXX object src/CMakeFiles/lmmsobjs.dir/core/SmfNoteRead.cpp.o`, `Linking CXX executable
../zene`), and `test-9-red-proof.log` fails on the new slot alone: `Totals: 6 passed, 1 failed`.
`build-10-restored.log` rebuilds the same object again, and `test-11-green-proof.log` is
`100% tests passed out of 1`.

### Gates

```
feature-check kads-new-p14-316-port (base 8e48d6bd3, 3 changed files; logs in <worktree>/build/feature-check)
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

Registration: no product file was added (`src/core/SmfNoteRead.cpp`, `include/SmfNoteRead.h` and
`tests/src/core/SmfNoteReadTest.cpp` are already fork files in `tests/fork-sources.txt`), and no
inherited file was modified, so neither `tests/fork-sources.txt` nor
`tests/upstream-modifications.txt` changes. The test file is 315 lines, below the 500-line cap.

## Collateral damage

- Saved projects and the import path: `prepareMidi()` already refused any file whose `endTick`
  passes `MaxSongLength` (1,919,808 ticks) at
  [src/core/ControlCommandsClipImportFile.cpp:175](../../src/core/ControlCommandsClipImportFile.cpp#L175),
  and a note start or end past `tick_t` implies `endTick` past that limit — so no MIDI file the
  importer accepted before is refused now. The refusal only changes what a *pure reader* reports for
  a file no caller could place.
- The new check cannot reject a caller that legitimately exceeds it: the note's position is later
  narrowed to `tick_t` in `fillMidi()` (`:316`), so a position past `tick_t` has no representation
  downstream. A file far into its own tick domain but inside `tick_t` (division 480, the control
  case) is still read exactly.
- No file format, save path or loader changed; the reader is not used by any loader.
- Undo and commands: unchanged — the importer's one-command/one-undo behaviour is untouched, and no
  command id, schema or snapshot changed.

## Self-check

**Asked: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
`git apply -R fix.patch` → EXIT 0 (`proof-revert-apply.log`); `cmake --build build --target zene
SmfNoteReadTest -- -j4` → EXIT 0 (`build-8-reverted.log`, which shows `SmfNoteRead.cpp.o` rebuilt and
`zene` relinked); `ctest -R '^SmfNoteReadTest$'` → **EXIT 8** (`test-9-red-proof.log`: `FAIL! :
SmfNoteReadTest::aNotePastTheEnginesTickRangeIsRefused() '!past.ok' returned FALSE. (a note starting
at 12,884,901,840 LMMS ticks was read as a success)`, `Totals: 6 passed, 1 failed`). Then `git apply
fix.patch` → EXIT 0 (`proof-apply.log`); rebuild → EXIT 0 (`build-10-restored.log`); `ctest` →
**EXIT 0** (`test-11-green-proof.log`, `100% tests passed out of 1`). The first RED run, before any
product change existed, was also EXIT 8 (`test-2-red.log`).

**Asked: The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
The test injects the bytes: three fixed SMF files built with the file's `smf()` helper and a `vlq()`
encoder (`tests/src/core/SmfNoteReadTest.cpp:73`), with the division and the delta chosen to make the
conversion land on either side of `INT32_MAX`. The oracle is the returned `SmfNoteRead` struct
(`ok`, `error`, `notes`, `endTick`). There is no file on disk, no event loop, no sleep, no thread and
no clock.

**Asked: The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
The cause is the missing range test where a note's position becomes known: `TrackWalk::close()`
(`src/core/SmfNoteRead.cpp:168-179`), which every note passes exactly once — by its note-off or
through `closeAll()`. Both exits from `readTrack()` report it (`:281`, `:285`), so neither close path
can return an unplaceable note. The only product caller (`ControlCommandsClipImportFile.cpp:167`,
`:316`) and the sibling converter (`SmfInterchangeReader.cpp:504-520`) were checked and are
consistent: the sibling refuses the same conversion, and the caller's narrowing is now guaranteed.
The `TrackResult` enum, its two producers and `refusalOf()` changed together; the family tests
(`ClipImportFileTest`, `SmfInterchangeTest`, `SmfInterchangeRoundTripTest`, `SmfNoteReadTest`) all
pass (`test-6-family.log`, 4/4, EXIT 0).

**Asked: No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
The reader is not on any load path — no project file, clip or note is read through it — so saved
data loads exactly as before. For the one caller that does use it, every file it accepted before is
still accepted: a position past `tick_t` implies `endTick > MaxSongLength`, which
`ControlCommandsClipImportFile.cpp:175` already refused. The check fires only where the value would
be narrowed into `tick_t`, so no legitimate caller is rejected; the in-range control case (division
480 → 26,843,546 ticks) reads exactly.

**Asked: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
Not applicable: the verdict is FIXED, and the pre-fix state is shown by the RED runs above
(`src/core/SmfNoteRead.cpp:169-179` before this change pushed every closed note, with the harness
printing a 12,884,901,840-tick start as a success).

## Other findings

- The inherited `plugins/MidiImport/MidiImport.cpp:414-422` (`readSMF`) still builds notes straight
  from `noteEvt->get_start_time() * ticksPerBeat` with no clamp, so the plugin importer can place a
  note past `MaxSongLength`/`tick_t` — the same class of defect, in a different reader that this
  finding's lane did not touch. Not changed here.
- `docs/qwen-fixes-2026-10/cluster-new-p10-270.md` lists `Note::endPos()` (`include/Note.h:344-348`)
  and `notekeys::sounding()` as int overflows on the same tick domain; both remain, and are outside
  this job.
