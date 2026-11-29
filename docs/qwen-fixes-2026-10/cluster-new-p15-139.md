FIXED

# new-p15-139: a play handle keeps a raw pointer to a deletable clip

new-p15-139: FIXED (round 2; round 1's FALSE-POSITIVE was sent back and is withdrawn)

## Verdict and cause (REAL)
The chase check identified a note handle's origin by `(const MidiClip* m_clip, sourceNoteId)`. Neither
part is unique over time:
- Deleting a clip does not release its note handles: `src/core/Clip.cpp:264` (`Clip::~Clip` only removes
  the clip from its track) and `src/tracks/MidiClip.cpp` `MidiClip::~MidiClip` (deletes the notes only).
  An unreleased handle therefore outlives its clip, and the clip's address can be reused.
- Note ids repeat once the project id counter is exhausted: `src/core/ProjectIds.cpp:64` (`successorOf`
  saturates at INT_MAX), `ProjectIds::allocate()` (~206) then hands out INT_MAX every time, and
  `src/core/Note.cpp:~706` accepts a stored id from a document.
- `src/tracks/InstrumentTrackNotes.cpp:199-216` (`noteIsAlreadySounding`) then matched the stale handle
  against a different note of a replacement clip at the same address, and the chase suppressed that note.
The stale pointer was never dereferenced (it was only compared), so there was no use-after-free, but
the chase identified the wrong note. That is the reviewer's point, and it is correct.

## Fix
- `include/MidiClip.h` / `src/tracks/MidiClip.cpp:46`: `MidiClip::playbackSerial()`, a `const std::uint64_t`
  per instance taken from a lock-free `std::atomic<std::uint64_t>` counter that starts at 1 (relaxed
  `fetch_add`) when the clip is constructed. A default member initializer gives the copy constructor a
  fresh serial too. A serial is never reused, and 2^64 constructions cannot exhaust it.
- `include/NotePlayHandle.h`, `src/core/NotePlayHandle.cpp:190-202`: `setClip()` stores the pointer and the
  clip's serial (`m_clipSerial`, 0 = no clip). It runs on the audio thread in `triggerNote` while the clip
  is alive and only reads a const integer. The new `originatesFrom(clip)` compares the stored pointer and
  serial with the live clip's and never dereferences the stored pointer.
- `src/tracks/InstrumentTrackNotes.cpp:212`: `noteIsAlreadySounding` uses `originatesFrom(clip)` instead of
  `clip() != clip`.
- Realtime: nothing new on the audio thread allocates, locks, waits or logs. The audio thread only reads
  a const member of the live clip and a plain field of the handle. The atomic increment runs only when a
  clip is constructed, which is never per period. There are no cross-thread writes: each handle field is
  written once, by the audio thread that triggers the note. No control command was added, no save format
  changed, and the serial is never persisted.
- Callers and siblings: `NotePlayHandle::setClip` has one caller (`InstrumentTrackNotes.cpp:292`).
  `NotePlayHandle::clip()` now has no readers but is kept as an accessor, documented as an identity tag
  that may dangle. Other `setClip`/`clip()` methods (NoteEditor, ShellSelection, SampleEditorDialog,
  AutomationNode, ...) belong to unrelated classes.

## Regression test
`tests/src/core/UnmuteChaseTest.cpp` slot `deletedClipsHandleDoesNotSuppressNewClipAtItsAddress`. With chase
on, it saturates the ids (`ProjectIds::observe(INT_MAX)`, reset by a scoped guard) and builds clip A by
placement new in a raw `::operator new(sizeof(MidiClip))` block, with note key 60 and id INT_MAX. It plays
from tick 96 and checks that one unreleased handle has sourceNoteId INT_MAX. It then destroys A in place
and builds clip B at the same address with a note of the same id (both checked). A seek to 160 must chase
B's note next to the ringing tail: handles {60, 60}. The test is deterministic: no threads, sleeps or wall
clock, and audio periods are rendered by hand.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-139.r2/logs)
- RED (test before the fix): `cmake --build build --target UnmuteChaseTest -j4 > build-1.log` EXIT=0;
  `cd build/tests && ctest -R UnmuteChaseTest --output-on-failure > test-1.log` EXIT=8 (8 passed, the new slot
  failed at UnmuteChaseTest.cpp:393: actual size 1, expected {60, 60}).
- GREEN: `cmake --build build --target zene -j4 > build-2.log` EXIT=0; `cmake --build build --target UnmuteChaseTest -j4 > build-3.log` EXIT=0;
  `ctest -R UnmuteChaseTest --output-on-failure > test-2.log` EXIT=0.
- Neighbours: `cmake --build build --target MpePlaybackTest MidiClipLinkedEditTest MidiClipControllersLoadTest -j4 > build-4.log` EXIT=0;
  `ctest -R "MpePlaybackTest|MidiClipLinkedEditTest|MidiClipControllersLoadTest|Chase" > test-3.log` EXIT=0 (100% passed out of 4).
- Step 4b: `git diff -- include/MidiClip.h include/NotePlayHandle.h src/core/NotePlayHandle.cpp src/tracks/InstrumentTrackNotes.cpp src/tracks/MidiClip.cpp > fix.patch` EXIT=0;
  `git apply -R fix.patch` EXIT=0; `cmake --build build --target zene UnmuteChaseTest -j4 > build-5.log` EXIT=0;
  `ctest -R UnmuteChaseTest --output-on-failure > test-4.log` EXIT=8 (deletedClipsHandleDoesNotSuppressNewClipAtItsAddress, UnmuteChaseTest.cpp:393, size 1 vs 2);
  `git apply fix.patch` EXIT=0; `cmake --build build --target zene UnmuteChaseTest -j4 > build-6.log` EXIT=0;
  `ctest -R UnmuteChaseTest --output-on-failure > test-5.log` EXIT=0 (100% tests passed out of 1).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log` EXIT=0:
  fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity ("no new item in your files"), file-length ("no new item in your files"): all PASS; RESULT: PASS.

## Registration
`InstrumentTrackNotes.cpp` and `UnmuteChaseTest.cpp` are fork sources. In `tests/upstream-modifications.txt`, one
existing entry each for `include/NotePlayHandle.h`, `src/core/NotePlayHandle.cpp`, `include/MidiClip.h` and
`src/tracks/MidiClip.cpp` gained a `; new-p15-139: ...` reason.

Delegation: Sonnet wrote the regression test, ran RED, implemented the fix I designed, ran GREEN and the
neighbouring tests, and updated the registrations. Its search for `clip()`/`setClip` users walked
`git ls-files` with awk because it had no fff tools in its session. I re-checked the one caller with fff
(`InstrumentTrackNotes.cpp:292`). Haiku ran the step 4b reverse/reapply proof and the gates. I reviewed every
diff and spot-checked the log tails (test-4 FAILED, test-5 and test-3 passed, gates PASS).

## Other findings
- The test file is now exactly 500 lines, at the file-length limit. The next addition to UnmuteChaseTest.cpp
  needs to go in a new file.

## Self-check
- Red/green: with the product change reverted (`git apply -R fix.patch`, rebuild build-5.log EXIT=0) the
  test exits 8 (test-4.log: `deletedClipsHandleDoesNotSuppressNewClipAtItsAddress` fails at
  UnmuteChaseTest.cpp:393, handle count 1 vs {60, 60}). With it reapplied (`git apply fix.patch`, build-6.log
  EXIT=0) it exits 0 (test-5.log: 100% tests passed out of 1).
- Deterministic: no wall clock, sleeps, threads or races. Audio periods are rendered by hand
  (`renderNextPeriod`, device stopped). The repeated id is injected with `ProjectIds::observe(INT_MAX)`. The
  address reuse is forced by placement new into one raw `::operator new(sizeof(MidiClip))` block, and the
  test asserts `clipB == raw`.
- At the cause and complete: the chase identity is the one place that compares a handle's clip
  (`InstrumentTrackNotes.cpp:212`). `NotePlayHandle::setClip` has one caller (`InstrumentTrackNotes.cpp:292`,
  live clip on the audio thread). `clip()` has no remaining readers. Both MidiClip constructors (normal and
  copy) get a fresh serial through the default member initializer. Handles that come from no clip keep
  serial 0, and `originatesFrom(nullptr)` is false, which matches the old `nullptr != clip` result because
  `noteIsAlreadySounding` is only called with a clip. The pooled NotePlayHandle placement-constructs, so the
  default member initializers reset `m_clipSerial` on reuse.
- No collateral damage: the serial is runtime-only. It is never saved or loaded, so project files and
  save/load behaviour are unchanged. No limit or check was added. Chase for live clips behaves as before:
  the same clip has the same serial, so the existing UnmuteChaseTest slots, including the overlapping-clip
  and twin-note dedup ones, pass (test-2.log, test-5.log EXIT=0). MidiClip, MPE and controller-load
  neighbours pass (test-3.log EXIT=0). Gates PASS (gates-1.log EXIT=0).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable. The verdict is FIXED, and round 1's FALSE-POSITIVE is withdrawn
  (see "Verdict and cause").
