FIXED

new-p17-95: A zero-duration note is serialized note-off first

Decision: REAL.

Evidence (file:line in this tree):

- `plugins/MidiExport/MidiFile.hpp:121` — `enum {NOTE_ON, NOTE_OFF, ...}`: NOTE_ON is 0, NOTE_OFF is 1.
- `plugins/MidiExport/MidiFile.hpp:202-205` — `Event::operator<` orders equal-time events by descending type (`this->time == b.time && this->type > b.type`), so at one tick every NOTE_OFF sorts before every NOTE_ON. That ordering is correct for adjacent notes (previous note off, next note on, same tick) and is kept.
- Before the fix, `addNote` (`MidiFile.hpp:228`) and `addNoteTicks` (`MidiFile.hpp:248`) unconditionally emitted the off at/before the on for an empty range: `addNoteTicks` with `endTick == startTick`, reversed ranges, and an `addNote` duration that truncates to zero file ticks all placed the note-off before its own note-on, so a reader ends the note before starting it and the on remains sounding.
- Callers checked: the only production note entry into this header is `MidiExport::writeMidiClipToTrack` (`plugins/MidiExport/MidiExport.cpp:353-354`, `addNoteTicks(note.pitch, note.volume, uint32_t(note.time) * scale, uint32_t(note.time + note.duration) * scale)`). `writeMidiClip` already skips XML notes with `len="0"` (`MidiExport.cpp:301`), but `processPatternNotes` recomputes Step durations with no non-zero floor (`MidiExport.cpp:395-398`, `qMin(..., next - cur), cutPos - it->time`), so a zero/negative duration can reach `addNoteTicks` on the pattern path; in any case the encoder's own input domain (the finding's `addNote`/`addNoteTicks` triggers) produced the stuck note, as the RED test below shows byte-for-byte.
- Sibling writer checked and not changed: `src/core/SmfInterchange.cpp` writes only the conductor (tempo/metre) track — "only the conductor track is written, so notes ... are not in the file" (`SmfInterchange.cpp:447-450`); it has no note on/off serialization to fix.

Fix (at the cause, both named entry points): `plugins/MidiExport/MidiFile.hpp:230-235` (`addNote` computes start/end file ticks first and returns when `endTick <= startTick`) and `plugins/MidiExport/MidiFile.hpp:250-251` (`addNoteTicks` returns when `endTick <= startTick`). An empty or reversed note is omitted entirely — the finding's first suggested fix, and the same treatment `writeMidiClip` already gives `len="0"` notes. Comparing computed file ticks (not the raw double duration) also covers a duration that truncates to zero ticks. Direct `addEvent` NOTE_ON/NOTE_OFF pairs are not a note API and are untouched; the adjacent-note off-before-on ordering at line 202-205 is unchanged. No other caller is affected: every non-empty range encodes byte-identically (see the regression test's expected bytes and the unchanged `MidiExportTest` cases).

Regression test: `tests/src/core/MidiExportTest.cpp:593` `MidiExportTest::aZeroDurationNoteIsOmittedNotSerializedNoteOffFirst()` — the existing test file for this area, which already includes this header (`MidiExportTest.cpp:61`). It feeds `addNoteTicks(60,100,240,240)`, `addNote(61,100,0.5,0.0)`, a reversed `addNoteTicks(62,100,480,240)` and a truncating `addNote(63,100,1.0,0.001)`, beside two ordinary same-pitch notes `240..480` and `480..720`, then asserts the encoded bytes equal exactly the two ordinary notes (on/off, delta 0, adjacent on, off): `81 70 90 60 100 / 81 70 80 60 100 / 00 90 60 100 / 81 70 80 60 100`. Injected integers only: no clock, sleep, thread or file; the same-pitch adjacent pair pins the kept off-before-on order.

Test-file length: the new test took `MidiExportTest.cpp` from 492 to 510 code lines and `feature_check.py` failed file-length (gates-1.log, EXIT 1 — not a gate edit, a real regression in a changed file). Following this file's own precedent (`docs/qwen-fixes-2026-10/sol-train-58-midi-export-length.md`, which extracted `FileSizeLimitTestSupport.h` for the same reason), the test's own SMF reader helpers were moved verbatim to the new `tests/src/core/MidiExportTestSupport.h` (parser at `:74`), registered in `tests/all-sources.txt` (after `MidiExportTest.cpp`) and `tests/fork-sources.txt` (beside `FileSizeLimitTestSupport.h`, list still ends with a newline). No existing assertion changed; `MidiExportTest.cpp` is now 434 code lines. `plugins/MidiExport/MidiFile.hpp` was already registered in `tests/upstream-modifications.txt:2310`, so no new entry is needed there.

## Commands and results

Builds run from the worktree, ctest from `build/tests`; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-95.r1/logs`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test added, no fix) | `cmake --build build --target MidiExportTest -j4` | 0 | build-1.log |
| RED test | `ctest -R MidiExportTest --output-on-failure` | 8 (FAIL!: aZeroDurationNoteIsOmittedNotSerializedNoteOffFirst, 'bytes == expected' returned FALSE; the other 16 cases passed) | test-1.log |
| GREEN build | `cmake --build build --target MidiExportTest -j4` | 0 | build-2.log |
| GREEN test | `ctest -R MidiExportTest --output-on-failure` | 0 | test-2.log |
| 4b save+revert fix | `git diff -- plugins/MidiExport/MidiFile.hpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | fix.patch |
| 4b rebuild reverted | `cmake --build build --target MidiExportTest -j4` | 0 | build-3.log |
| 4b test reverted (must FAIL) | `ctest -R MidiExportTest --output-on-failure` | 8 (same FAIL!) | test-3.log |
| 4b reapply fix | `git apply .../logs/fix.patch` | 0 | |
| 4b rebuild reapplied | `cmake --build build --target MidiExportTest -j4` | 0 | build-4.log |
| 4b test reapplied (must PASS) | `ctest -R MidiExportTest --output-on-failure` | 0 | test-4.log |
| zene rebuild (header user) | `cmake --build build --target zene -j4` | 0 | build-5.log |
| Gates before extraction | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 (FAIL file-length: MidiExportTest.cpp 510 code lines) | gates-1.log |
| Build after parser extraction | `cmake --build build --target MidiExportTest -j4` | 0 | build-6.log |
| Test after extraction | `ctest -R MidiExportTest --output-on-failure` | 0 | test-5.log |
| Gates, new header not yet staged | `python3 .../feature_check.py <worktree>` | 1 (fork-sources/all-sources-reproduce: recipe derives from `git ls-files`, untracked header not yet listed) | gates-2.log |
| Stage explicit paths | `git add plugins/MidiExport/MidiFile.hpp tests/src/core/MidiExportTest.cpp tests/src/core/MidiExportTestSupport.h tests/all-sources.txt tests/fork-sources.txt` | 0 | |
| Gates after staging | `python3 .../feature_check.py <worktree>` | 0 (RESULT: PASS, all 8 gates) | gates-3.log |
| Final 4b (final test structure): save+revert | `git diff HEAD -- plugins/MidiExport/MidiFile.hpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | fix.patch |
| Final 4b rebuild reverted | `cmake --build build --target MidiExportTest -j4` | 0 | build-7.log |
| Final 4b test reverted (must FAIL) | `ctest -R MidiExportTest --output-on-failure` | 8 (FAIL! at MidiExportTest.cpp:610; 16 passed, 1 failed) | test-6.log |
| Final 4b reapply fix | `git apply .../logs/fix.patch` | 0 | |
| Final 4b rebuild reapplied (rebuilds midiexport plugin + test) | `cmake --build build --target MidiExportTest -j4` | 0 | build-8.log |
| Final 4b test reapplied (must PASS) | `ctest -R MidiExportTest --output-on-failure` | 0 (1/1 Passed) | test-7.log |
| Final zene rebuild | `cmake --build build --target zene -j4` | 0 | build-9.log |

The pre-report `submit_check.py` run (submit-1.log, EXIT 1) showed only the expected not-yet-done items at that point (nothing committed, report missing) plus the then-open file-length gate FAIL, which the extraction above closed (gates-3.log PASS).

## Self-check

- **Regression fails without the fix and passes with it:** RED `ctest -R MidiExportTest` EXIT 8 with only the test present (test-1.log), and again EXIT 8 after reverting only the product fix in the 4b cycle on the final structure (test-6.log, FAIL! at MidiExportTest.cpp:610); GREEN EXIT 0 with the fix (test-2.log, test-7.log 1/1 Passed). The other 16 MidiExportTest cases pass in both states (test-6.log totals: 16 passed, 1 failed — the new case).
- **Deterministic:** the test calls `MIDITrack::addNote`/`addNoteTicks`/`writeEventsToBuffer` with fixed literal pitches/ticks and compares against hand-computed bytes (240-tick VLQ `81 70`). No wall clock, sleep, race, file or engine session is involved in the failing assertion.
- **Fix at the cause and complete:** both named entry points are guarded on computed file ticks (`MidiFile.hpp:235` and `:251`), so every caller (the production `MidiExport.cpp:353` `addNoteTicks`, and any `addNote` caller) gets the same omission, including truncation-to-zero and reversed ranges. The sibling conductor writer (`src/core/SmfInterchange.cpp`) serializes no notes and was checked, not changed. Direct `addEvent` pairs keep their existing semantics; the equal-time ordering at `MidiFile.hpp:202-205` is deliberately unchanged so adjacent notes still write off-before-on.
- **No collateral damage:** the guard changes output only for notes with `endTick <= startTick`, i.e. notes with no sounding length that previously serialized as a stuck note; all ordinary notes encode byte-identically (expected bytes in the new test plus the unchanged tempo-map, exact-timing, dense-track and zero-step cases in `MidiExportTest`, all passing). No format, project or saved-data change; old projects load exactly as before. No new limit rejects a legitimate note — a note must end after it starts to sound at all. The test-support extraction moved helper code verbatim (parser now in `MidiExportTestSupport.h`); no existing assertion was altered.
- **ALREADY-FIXED / FALSE-POSITIVE case:** not applicable — verdict is FIXED on REAL evidence: `MidiFile.hpp:121` (NOTE_OFF > NOTE_ON) with `:202-205` (equal-time descending type) puts an empty note's off before its on, and the RED run (test-1.log/test-6.log, EXIT 8) shows those bytes concretely.
- **Realtime, undo, commands:** the MIDI writer runs only on export, never on the audio thread; the change is two integer compares and returns in the export path — no allocation, lock, logging or control command added, and no undo surface exists here.
- **Registration and gates:** new test-support header registered in `tests/all-sources.txt` and `tests/fork-sources.txt` (both ending with a newline check: fork list verified); `MidiFile.hpp` already in `tests/upstream-modifications.txt:2310`. Final `feature_check.py` EXIT 0, RESULT: PASS (gates-3.log). The interim gates-1/gates-2 EXIT 1 results above are recorded, not hidden: file-length (fixed by the precedented extraction, no baseline or limit touched) and the untracked-header recipe mismatch (fixed by staging the explicit paths).
- **Not addressed (out of scope):** a direct `addEvent` NOTE_OFF/NOTE_ON pair at one tick added by hand (not a note API; no production caller does this) still serializes off-first by design — pairing cannot be identified at that layer, and changing the global equal-time order would break adjacent notes.

## Other findings

None noticed.
