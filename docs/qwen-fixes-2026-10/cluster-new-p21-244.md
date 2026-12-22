FIXED

cluster new-p21-244: FIXED

## The defect (REAL)

`MidiExport::tryExport` builds `plists` — one inner vector per song `Track::Type::Pattern` track
(`plugins/MidiExport/MidiExport.cpp:118` declares it, `:183` is the only `push_back`, inside the
`for (Track* track : tracks)` loop) — and then, in the pattern-store loop (`:189`), walks a SECOND,
independently sized list: the store instrument track's saved `<midiclip>` children. Before the fix
it took one `plists` entry per clip with a bare iterator:

- `:195` `auto itr = plists.begin();`
- `:224` `std::vector<std::pair<int,int>> &plist = *itr;` — no bounds check
- `:275` `++itr`

Nothing constrains the store's clip count to the song's pattern-track count. The store's clips come
from the track's own state (`InstrumentTrack::saveState` writes one `<midiclip>` per clip, and a
project's `<patternstore>` is restored as written), `Track::createClipsForPattern`
(`src/core/Track.cpp:1262`) can extend a store track's clip list to any pattern index, and
`Song::exportProjectMidi` (`src/core/Song.cpp:3064-3075`) passes the two lists straight through.
A store clip for a pattern that no `PatternTrack` names therefore made the loop dereference
`plists.end()`.

Measured, not argued. The new test drives the product (`project.export_midi`) into that state; the
unfixed exporter dies at address 0 inside `tryExport` (`test-1.log`, `test-3-without-fix.log`):

```
Received signal 11 (SIGSEGV), code SEGV_MAPERR, ... accessing address 0x0000000000000000
   0x... <lmms::MidiExport::tryExport(...)+7878>:  mov (%rax),%r10
```

That is `*plists.begin()` on an empty vector (`plists` is empty because the song has no pattern
track left, and the store still holds one clip).

The finding's wording — "`plists` is sized by pattern clips" — is imprecise: it is sized by pattern
*tracks*. Its defect, trigger and suggested remedy (`check itr != plists.end()` before
dereferencing) are right.

## The fix

`plugins/MidiExport/MidiExport.cpp:222-229` — skip the clip when the per-pattern list is exhausted:

```cpp
// ONE plist per song PatternTrack, but the store's clip list is its own: a clip
// for a pattern that has no pattern track (a restored <patternstore> is not
// cross-checked against the song's tracks) has no placement in the song and so
// contributes no notes. It must never be read past the end of `plists`.
if (itr == plists.end()) { continue; }
std::vector<std::pair<int,int>> &plist = *itr;
```

Why skip rather than refuse the export: a store clip whose pattern has no `PatternTrack` has no
placement in the song — nothing in the song editor can reference that pattern — so the export of
what the song plays is unchanged by leaving it out, and the header's `nTracks` count (computed at
`:105-106` from the store's instrument tracks) still matches the MTrks actually written, because
the track is still written; only its notes are omitted. Refusing instead would reject the whole
MIDI export of a project that otherwise plays and exports fine, which the "no collateral damage"
rule forbids. When the counts agree — every state the GUI itself maintains, and every fixture in
the test file — the guard never trips, so behaviour outside the bug is identical.

No header changed, no new allocation or lock on any audio path (this is the export thread, and the
guard adds a pointer comparison), no control command, no undo step.

## The regression test

`tests/src/core/MidiExportTest.cpp:605` `aStoreClipWithoutAPatternTrackIsSkippedNotReadPastTheEnd`
(includes `ControlVocabulary.h` for `control::trackIdOf` at `:52`). It builds the state through the
product, in the same file and the same way as the neighbouring pattern-store case:

1. a pattern track, then a pattern-store instrument track (which gets pattern 0's clip);
2. `Engine::patternStore()->createClipsForPattern(1)` — the store's clip list follows the patterns
   it holds, not the song's tracks; a note goes into each clip;
3. `track.remove` of the song's only pattern track (the user's File > Delete). The store keeps its
   last clip, so `Engine::patternStore()->numOfPatterns() == 0` while `store->numOfClips() == 1`
   (both asserted, so the case cannot go vacuous);
4. `project.export_midi`, then the test's own SMF reader: format 1, conductor + the store instrument
   (2 MTrks), and **0** note-ons — the orphan clip's note is not placed anywhere.

No timing, no sleeps, no races: the state is built synchronously and the export is called once.

## Test matrix

| Path | Coverage |
| --- | --- |
| Normal path (store clips == pattern tracks) | existing `aZeroStepPatternExportsWithoutDividingByZero` (`:565`) — still passes; the guard cannot trip |
| Matched song-side clips / timing | existing `tempoMapChangesAreWrittenToTheConductorTrack`, `instrumentTracksCarryNameProgramChannelAndExactTiming`, `anUnsetChannelIsWrittenOnChannelOne`, `aDenseTrackIsWrittenWhole` — all pass |
| Failure path (the bug): store clip with no pattern track, per-pattern list empty | new test: pre-fix SIGSEGV at 0x0 in `tryExport`; post-fix export succeeds, 0 notes |
| Exhaustion | the same case is the exhaustion extreme (empty list). The mismatch with a non-empty list (a store clip past the last pattern track) is covered by the same guard; the crash above proves the dereference was the defect |
| Reconfiguration | the test removes the pattern track between building the store clips and exporting — the reconfigured state is what the export sees |
| Audio thread | not touched: `tryExport` runs on the control/GUI thread; no allocation, lock, wait or log added to any render path |
| Platform | no Qt-6-only API, no platform-specific call, no new file; the test uses `QTemporaryDir` and `QDomDocument` only |

## Commands and results

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-244.r1/logs/`. Builds ran from the
worktree as `cmake --build build --target MidiExportTest -j4 > <log> 2>&1`; tests ran from
`build/tests` as `ctest -R MidiExportTest --output-on-failure > <log> 2>&1`. Exit codes were
appended by the same shell command that ran them (never piped).

| Step | Log | EXIT |
| --- | --- | --- |
| RED build (test added, fix not applied) | `build-1.log` | 0 |
| **RED run** | `test-1.log` | **8** — `***Exception: SegFault`; `Received signal 11 ... accessing address 0x0000000000000000`, in `aStoreClipWithoutAPatternTrackIsSkippedNotReadPastTheEnd` |
| GREEN build (fix applied) | `build-2.log` | 0 |
| **GREEN run** | `test-2.log` | **0** — `100% tests passed out of 1` |
| 4b: `git diff -- plugins/MidiExport/MidiExport.cpp > logs/fix.patch` | `fix.patch` (16 lines) | 0 |
| 4b: `git apply -R logs/fix.patch` | `fix.patch` reverted in tree | 0 |
| 4b build (fix reverted) | `build-3-without-fix.log` | 0 |
| 4b run (fix reverted) | `test-3-without-fix.log` | **8** — `***Exception: SegFault`, same signal at 0x0 in the new test |
| 4b: `git apply logs/fix.patch` | `4b-exits.txt` (`REAPPLY_EXIT=0`) | 0 |
| 4b build (fix restored) | `build-4-with-fix.log` | 0 |
| 4b run (fix restored) | `test-4-with-fix.log` | **0** — `100% tests passed out of 1` |
| Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | **0** — every row PASS (`RESULT: PASS`) |

The `ctest -R MidiExportTest` family is the whole `MidiExportTest` binary: 13 test functions
(`./MidiExportTest -functions`), 12 of them pre-existing. With the fix ctest reports `Passed`
(EXIT 0), i.e. every slot passes, including `aZeroTempoIsNotEncoded`, which the RED run never
reached: there the 11 pre-existing tests before the new slot and `initTestCase` passed and the
SIGSEGV stopped the run at the new slot.

Registration: the inherited file I changed is listed in `tests/upstream-modifications.txt`
(last line: `plugins/MidiExport/MidiExport.cpp  cluster new-p21-244: ...`); the test file is not new
and is already registered in `tests/fork-sources.txt:2884`.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R logs/fix.patch` EXIT 0, `cmake --build build --target MidiExportTest -j4` EXIT 0
   (`build-3-without-fix.log`), `ctest -R MidiExportTest` **EXIT 8** (`test-3-without-fix.log`):
   `***Exception: SegFault` with `Received signal 11 (SIGSEGV) ... address 0x0000000000000000`,
   stopped at `aStoreClipWithoutAPatternTrackIsSkippedNotReadPastTheEnd`. Restored:
   `git apply logs/fix.patch` EXIT 0, build EXIT 0 (`build-4-with-fix.log`), `ctest -R MidiExportTest`
   **EXIT 0** (`test-4-with-fix.log`, `100% tests passed out of 1`). The first RED run
   (`test-1.log`, EXIT 8) is the same crash with no product change in the tree at all.
2. **The test is deterministic.** No wall-clock, sleeps, threads, timers or injected timestamps: the
   state is built synchronously with the product's own APIs (`Track::create`,
   `PatternStore::createClipsForPattern`), the pattern track is removed by one `track.remove`
   command, the two facts the case depends on are asserted (`numOfPatterns() == 0`,
   `numOfClips() == 1`), and `project.export_midi` is called once. The defective read is a
   null/one-past-the-end dereference, so the same state always reaches it: address `0x0` in all
   three unfixed runs.
3. **The fix is at the cause and complete.** Every use of `itr` is accounted for:
   `plugins/MidiExport/MidiExport.cpp:195` (begin), `:228` (the new guard), `:229` (the dereference),
   `:275` (the increment) — the increment is only reached when the guard passed, so
   `itr < end()` and `++itr <= end()`; no path reads or advances a past-the-end iterator. The other
   two uses of `plists` (`:118` declaration, `:183` push_back) are untouched. `MidiExport` is the
   only `ExportFilter::tryExport` implementation (`include/ExportFilter.h:96` is the abstract
   declaration, `plugins/MidiExport/MidiExport.h:83` the only override) and
   `Song::exportProjectMidi` (`src/core/Song.cpp:3073`) its only product caller, so there is no
   sibling path of the same family to keep consistent. No header changed; no control command,
   schema, undo step or command snapshot moved (no `ControlCommands*` file is in the diff).
4. **No collateral damage.** The guard trips only when a store clip has no corresponding pattern
   track; wherever the counts agree — every state the GUI maintains, and every fixture in the
   binary — the loop is byte-identical to before, which the 12 pre-existing tests confirm
   (`test-2.log` / `test-4-with-fix.log`, EXIT 0), including the pattern-store normal path
   `aZeroStepPatternExportsWithoutDividingByZero`. No serialisation code changed, so old projects
   load exactly as before, and a project whose store is inconsistent now exports everything it can
   place instead of crashing. The check accepts what it cannot place instead of refusing an export
   that used to succeed.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — the verdict is FIXED. Independence of the
   claim: the same binary, same test, with the only product change removed, crashes inside
   `MidiExport::tryExport` at `*plists.begin()` (`test-1.log`, `test-3-without-fix.log`).

## Other findings

- The same loop maps the Nth store `<midiclip>` to the Nth `PatternTrack` **by order**, not by the
  clip's own `pos` (pattern index). With `createClipsForPattern` the clip list is always contiguous
  from pattern 0, so the two agree; a project whose store clips are sparse would be mapped wrong
  (notes exported under the wrong pattern) even though nothing is read out of bounds. Not touched
  here: it is a different defect from the out-of-bounds access in this finding.
- `Track::getClip` (`src/core/Track.cpp:1171-1184`) creates a clip when asked for one past the end,
  which is why `PatternStore::fixIncorrectPositions`/`lengthOfPattern` can silently grow a store
  track. It is the mechanism that lets a store over a pattern list longer than the song's exist.
