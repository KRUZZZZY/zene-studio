ALREADY-FIXED

# cluster new-p9-273: MIDI export can overrun its fixed track buffer

Verdict: **ALREADY-FIXED** on `bugs/qwen-new-p9-273`. The defect was real in the code the
finding describes, and it was removed earlier on this branch by commit
`65970050a3b5e7d27bbea9a6f3528e974b9c8d97` ("MIDI track writer never overruns or truncates a
dense track", Q050-020), which is an ancestor of HEAD. The writer now appends to growable byte
vectors and refuses a body the SMF chunk length cannot record. The branch carries the matching
regression test and it passes here.

The finding names `plugins/MidiExport/MidiFile.hpp:300`; that is where the current
`writeToBuffer` comment begins, not a cap. No `MAX_TRACK_SIZE` and no fixed track buffer exist in
the worktree (searched with the fff tools: 0 matches).

## The reported defect, in the pre-fix code

`git show 65970050a3^:plugins/MidiExport/MidiFile.hpp` (saved as
`logs/old-MidiFile.hpp.txt`):

- old `:227` `template<const int MAX_TRACK_SIZE>` — the track was parameterised by a byte cap.
- old `:339-342` in `writeEventsToBuffer`:
  `start += e.writeToBuffer(buffer+start);` then `if (start >= MAX_TRACK_SIZE) { break; }` —
  the event is written **before** the cap is checked, exactly as reported.
- old `:347-350` `writeToBuffer` allocates `uint8_t eventsBuffer[MAX_TRACK_SIZE];` on the stack
  and `:358` `memmove`s the reported size out of it.
- old `plugins/MidiExport/MidiExport.h:42-43`
  `const int BUFFER_SIZE = 50*1024; using MTrack = MidiFile::MIDITrack<BUFFER_SIZE>;` — the 50 KiB.

So the finding was REAL at that revision.

## The current code cannot overrun

`plugins/MidiExport/MidiFile.hpp`:

- `:44-45` states the contract: every writer appends to a growable byte vector; a track is
  written whole up to the 32-bit SMF chunk length; a larger one is refused, never truncated.
- `:286-298` `writeEventsToBuffer(vector<uint8_t> &out)` appends every encoded event. No cap, no
  fixed buffer, no check to race with a write.
- `:304-321` `writeToBuffer(out, maxBody = SmfMaxChunkBody)` builds a local growable `body`
  (`:306`), appends end-of-track (`:308-312`), and checks `body.size() > maxBody` at `:313`
  **before** writing the chunk id, length or payload — on refusal it returns false and `out` keeps
  exactly the bytes it had. `SmfMaxChunkBody` is `0xFFFFFFFF` (`:42`), the SMF 32-bit field limit.

Callers and siblings:

- `plugins/MidiExport/MidiExport.h:42` `using MTrack = MidiFile::MIDITrack;` — the 50 KiB template
  argument is gone.
- `plugins/MidiExport/MidiExport.cpp:93-103` `writeChunk` writes every chunk (header `:110`,
  conductor `:115`, each track through the same lambda) into one growable
  `std::vector<uint8_t> chunk`, and stops writing further chunks once one is refused.
  `MIDITrack::writeToBuffer` has exactly one caller, `MidiExport.cpp:101` (fff grep).
- `plugins/MidiExport/MidiFile.hpp:100-110` `MIDIHeader::writeToBuffer` returns `bool` so the
  shared `writeChunk` handles it uniformly.
- The sibling SMF writer `src/core/SmfInterchange.cpp:74-137` appends to `QByteArray`; it has no
  fixed buffer either. fff `multi_grep` for `eventsBuffer`, `BUFFER_SIZE`, `MAX_TRACK_SIZE`,
  `uint8_t buffer` across `plugins/MidiExport/**` and `src/core/SmfInterchange.cpp`: 0 matches.

The fix commit is on this branch, followed by two later fixes to the same writer that keep the
invariant:

```
$ git merge-base --is-ancestor 65970050a3 HEAD; echo "ANCESTOR_EXIT=$?"
ANCESTOR_EXIT=0
```

`53281090a1` (refuse MTrk bodies the 32-bit chunk length cannot record) and `7c63daf254`
(refuse a zero tempo before encoding) are also ancestors and touch the same file.

## Regression test

`tests/src/core/MidiExportTest.cpp:344-368` `aDenseTrackIsWrittenWhole` (added by the fix
commit): 6,000 sequential notes, about 60,011 encoded bytes, well over the old 50 KiB cap. It
asserts 6,000 note-ons, 6,000 note-offs, the exact last note-off tick
`(5999*48+24)*10`, and a final end-of-track meta event (`0xFF` / `0x2F`). It is deterministic:
fixed tick positions, no clock, no sleeps, no threads.

## Commands and exit codes (this session)

```
$ cmake --build build --target MidiExportTest -j4
  > logs/build-1.log 2>&1          # "Built target MidiExportTest", EXIT=0

$ cd build/tests && ctest -R MidiExportTest --output-on-failure
  > logs/test-1.log 2>&1
  1/1 Test #422: MidiExportTest ... Passed    0.65 sec
  EXIT=0

$ QT_QPA_PLATFORM=offscreen ./MidiExportTest aDenseTrackIsWrittenWhole
  > logs/test-2.log 2>&1
  PASS   : MidiExportTest::aDenseTrackIsWrittenWhole()
  Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 569ms
  EXIT=0

$ python3 .../qwen/feature_check.py <worktree>
  > logs/gates-1.log 2>&1
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length; RESULT: PASS
  GATES_EXIT=0
```

## Proving the defect and the fix (pre-fix code under ASan)

Procedure step 4b (reverse the product patch) has nothing to reverse here: this branch has no
product change from me, and the pre-fix revision predates the vector API the repo test uses
(`MidiExportTest.cpp:380`, `:389`, `:612`), so the test cannot compile against it. Instead I
extracted the pre-fix product header from git and ran the same workload under AddressSanitizer,
in scratch (`$TMPDIR/qwen-273-asan`, deleted afterwards; harness copies kept in `logs/`):

```
$ g++ -std=c++20 -g -O1 -fsanitize=address old_main.cpp -o old_main   # COMPILE_OLD_EXIT=0
$ g++ -std=c++20 -g -O1 -fsanitize=address new_main.cpp -o new_main   # COMPILE_NEW_EXIT=0

$ ASAN_OPTIONS=detect_leaks=0 ./old_main > logs/asan-run-prefix.log 2>&1
PREFIX_EXIT=1
  ==618==ERROR: AddressSanitizer: stack-buffer-overflow ... WRITE of size 1
    #0 MidiFile::writeVarLength(unsigned int, unsigned char*) MidiFileOld.hpp:66
    #1 MidiFile::Event::writeToBuffer(unsigned char*) const MidiFileOld.hpp:143
    #2 MidiFile::MIDITrack<51200>::writeEventsToBuffer(unsigned char*, int) const
       MidiFileOld.hpp:339
    #4 MidiFile::MIDITrack<51200>::writeToBuffer(unsigned char*, int) const
       MidiFileOld.hpp:350
  [32, 51232) 'eventsBuffer' (line 349) <== Memory access at offset 51232 overflows this variable

$ ASAN_OPTIONS=detect_leaks=0 ./new_main > logs/asan-run-current.log 2>&1
CURRENT_EXIT=0
  current writer ok=1 bytes=60011 (old cap 51200)
  over-limit ok=0 out=1 first=0xAA
```

The red run is the pre-fix product code writing the event at `:339` and overflowing the stack
buffer named by ASan as `eventsBuffer` — the reported bug, reproduced. The green run is the
current header: the same 6,000-note track is written whole (60,011 bytes, over the old cap) and an
over-limit call is refused with the output untouched.

## Test matrix

| Path | Evidence |
| --- | --- |
| Normal/dense path | `aDenseTrackIsWrittenWhole` PASS; 60,011-byte track written whole |
| Failure path (over limit) | `aTrackBodyBeyondTheChunkLengthIsRefused` PASS in the family run; `new_main` `over-limit ok=0 out=1 first=0xAA` |
| Exhaustion of the old cap | pre-fix ASan abort at exactly 51,232 bytes (`eventsBuffer` 51,200); current code has no such cap, only the SMF 32-bit limit |
| Other event kinds / reconfiguration | `aZeroTempoIsNotEncoded` and the rest of MidiExportTest in the family run, all PASS |
| Audio-thread constraints | Export is file I/O on the control thread (`MidiExport.cpp` writes a `QFile`); no process/render/play code touched; nothing new allocates on the audio thread |
| Platforms | Header-only STL/Qt writer, no platform-specific code; built and run here with Qt 6.12, g++ 16.2.1, RelWithDebInfo |
| Old projects / saved data | No project or save format change; SMF output for tracks under 4 GiB is byte-identical (same 480 ppq, same delta encoding) |

## Self-check

1. **Does the regression test fail with the product change reverted and pass with it (exit
   codes)?** The claim is ALREADY-FIXED, so this branch holds no product change to revert. The red
   evidence is the pre-fix product code from git, run under ASan: EXIT=1 with
   `stack-buffer-overflow ... 'eventsBuffer' (line 349)` at `writeEventsToBuffer` line 339. The
   green evidence is the branch test EXIT=0 (both `ctest -R MidiExportTest` and the single
   function) and the current-header harness EXIT=0. A literal reverse-patch cannot build the repo
   test against the pre-fix API — evidence the overrunning writer is gone, not merely bypassed.
2. **Is the test deterministic?** Yes. It uses fixed tick positions (`k*48`, note length 24) and
   no clock, sleep, thread or external state. The scratch harness likewise injects exact ticks.
3. **Is the fix at the cause and complete?** It removes the fixed buffer and the cap from the
   writer itself (`MidiFile.hpp:286-321`), so there is no path that writes before checking. The
   only caller of `MIDITrack::writeToBuffer` (`MidiExport.cpp:101`) handles the refusal and stops
   writing; `MIDIHeader::writeToBuffer` stays uniform; the sibling `SmfInterchange.cpp` writer is
   growable too. fff searches find no `MAX_TRACK_SIZE`, `BUFFER_SIZE` or fixed event buffer left.
4. **No collateral damage?** The SMF byte stream for anything under the 4 GiB chunk limit is
   unchanged (same encoding, same chunk layout), no serialisation or project format changed, and
   the only limit is the format's own 32-bit chunk length, which no reader could parse beyond. No
   test, gate or ratchet was changed.
5. **ALREADY-FIXED evidence.** `plugins/MidiExport/MidiFile.hpp:286-321` (growable writer,
   refusal before any chunk byte), `plugins/MidiExport/MidiExport.h:42` (alias without the cap),
   `plugins/MidiExport/MidiExport.cpp:93-103` (single growable chunk buffer), and the ancestor
   check `ANCESTOR_EXIT=0` for `65970050a3`.

## Other findings

- The finding's `plugins/MidiExport/MidiFile.h` / line 300 is stale: the file is `MidiFile.hpp`,
  and line 300 is now a comment.
- The pre-fix writer also appended the four end-of-track bytes after the cap check, outside any
  bound (`writeMIDIToBuffer`, `old-MidiFile.hpp.txt:304-315`); the current writer appends them
  into the growable body and includes them in the size check (`MidiFile.hpp:308-313`).
