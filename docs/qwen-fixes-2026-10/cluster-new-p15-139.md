FALSE-POSITIVE

# Cluster new-p15-139: "A play handle retains a raw pointer to a deletable clip"

Finding: `include/NotePlayHandle.h` `clip()` / `setClip()` keep a non-owning `const MidiClip*` that can
outlive the clip; the finding says a chase check could misidentify a new clip at the same address, and
that dereferencing the pointer would be a use-after-free.

## Verdict: FALSE-POSITIVE

No code dereferences the pointer. The one reader only compares it, together with a note id that is
unique across the project. That pair can match a reallocated clip only when that clip holds the very
note the old handle was triggered from, and in that case the answer ("already sounding") is the same one
the live clip would give.

### Evidence (file:line, this branch)

1. **The pointer is a tag, never dereferenced.**
   - `include/NotePlayHandle.h:254-262`: `clip()` returns `m_clip`, and `setClip()` stores it. No other
     member function reads it.
   - `include/NotePlayHandle.h:502`: `const MidiClip* m_clip = nullptr;`
   - The only writer is `src/tracks/InstrumentTrackNotes.cpp:290` (`handle->setClip(trigger.clip)`).
   - The only reader is `src/tracks/InstrumentTrackNotes.cpp:210`:
     `if (noteHandle->clip() != clip || noteHandle->sourceNoteId() != id) { continue; }`. This is a
     pointer comparison, not a dereference.
   - Searches with fff for `->clip()`, `.clip()` and `setClip(` over `src/`, `include/` and `tests/`
     found no other use on a `NotePlayHandle`. Every other hit is a different class: `ShellSelection`,
     `SampleEditorDialog`, the note editor, `AutomationNode::setClip` at `src/core/AutomationClip.cpp:165`.
   - So nothing can cause a use-after-free. In C++20 ([basic.stc.general]/4), comparing an invalid
     pointer value is implementation-defined, not undefined, and every supported compiler compares the
     address bits.

2. **A match needs the same project-unique note id as well as the same address.**
   - `noteIsAlreadySounding` (`src/tracks/InstrumentTrackNotes.cpp:199-216`) matches a handle only when
     all three agree: track, clip pointer and `sourceNoteId() == note.id()`. It also skips released
     tails.
   - Note ids are never handed out twice: `src/core/Note.cpp:334-347` (`setId` calls
     `ProjectIds::observe`).
   - A copied note gets a fresh id. Clipboard and duplicate copies keep their constructor id
     (`src/core/Note.cpp:698-714`, only a document element restores its id), and `MidiClip`'s copy
     constructor clones its notes (`src/tracks/MidiClip.cpp:67-70`, `Note::clone()`).
   - An id that a load would duplicate is reassigned (`src/core/Song.cpp:2020-2039`).
   - So a newly allocated clip at a dead clip's address can match the old handle only if it holds a note
     restored from the document with the same id: an undo or redo of that clip's removal, which brings
     back the very note the handle was triggered from.

3. **In that one case, the result is the contract's result.**
   - The chase check is meant to stop an under-playhead note from sounding twice when "a seek or loop
     left [it] ringing [and it] already has a live handle" (`src/tracks/InstrumentTrackNotes.cpp:194-196`).
   - Identity is by clip and note id, not by note content (`InstrumentTrackNotes.cpp:201-204`). An edit
     to a note on a live clip, which never moves its address, gets the same answer.
   - So after undo-remove, when the address is reused, the old handle really is sounding that note, and
     "already sounding" is the same answer the clip would get if it had never been deleted. Nothing is
     misidentified.

4. **Other lifetimes that could bring a stale pair back are closed.**
   - Song stop and pause clear every note handle: `src/core/Song.cpp:1238` and `:1313`
     (`Engine::audioEngine()->clear()`). `clearProject()` calls `stop()` (`src/core/Song.cpp:1777-1780`),
     so a project reload, which resets the id counter, drops every handle before new clips exist.
   - A deleted instrument track silences its notes: `src/tracks/InstrumentTrack.cpp:228-229`
     (`silenceAllNotes(true)`). The `instrumentTrack() != this` filter at `InstrumentTrackNotes.cpp:209`
     therefore cannot match a stale track either.

### Why the suggested fix was not applied

The finding suggests clearing `m_clip` when the clip is destroyed. That would mean walking the
audio-thread handle list from the GUI thread in `~MidiClip`, which needs either a lock against the render
or a handshake through the audio engine. It adds a cross-thread write for a value no code dereferences,
and it would change the behaviour in point 3. With no defect to fix, there is no regression test and no
product change: a test cannot fail on behaviour that is correct.

## Commands run (EXIT codes)

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-139 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-139.r1/logs/gates-1.log 2>&1; echo EXIT=$?` printed **EXIT=0**. The table in `logs/gates-1.log`:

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

- No build or ctest was run: there is no product change and no regression test, because the verdict is FALSE-POSITIVE.

## Self-check

- **Regression test fails without the change and passes with it:** not applicable. The verdict is
  FALSE-POSITIVE, so there is no product change to revert and no test. A test cannot fail on behaviour
  that is correct (Evidence 1 to 3). No build or ctest was run.
- **Test is deterministic:** not applicable, because no test was added.
- **Fix is at the cause and complete; every caller and sibling checked:** no fix was made. I checked
  every use of the pointer. There is one writer (`src/tracks/InstrumentTrackNotes.cpp:290`) and one
  reader (`:210`), and the reader only compares (Evidence 1). The other lifetime that holds a raw pointer
  here, the instrument track, is closed by `silenceAllNotes(true)` in `~InstrumentTrack`
  (`src/tracks/InstrumentTrack.cpp:228-229`). Project replacement clears every handle
  (`src/core/Song.cpp:1777-1780`, `:1313`).
- **No collateral damage:** no product file changed. `git diff` against the base shows only this
  report, and the gates in `logs/gates-1.log` reported RESULT: PASS. Old projects and saved data are
  untouched.
- **FALSE-POSITIVE evidence:** the pointer is never dereferenced (`include/NotePlayHandle.h:254-262`,
  `src/tracks/InstrumentTrackNotes.cpp:210`). A match also needs a project-unique note id
  (`src/core/Note.cpp:334-347`, `:698-714`; `src/core/Song.cpp:2020-2039`). The one case where an
  address can be reused gives the contract's answer (`src/tracks/InstrumentTrackNotes.cpp:194-204`).

## Other findings

- If a clip is deleted while one of its notes is held (not released), the handle keeps sounding until
  its own length ends; nothing in `Track::removeClip` (`src/core/Track.cpp:1118-1134`) or
  `MidiClip::~MidiClip` (`src/tracks/MidiClip.cpp:76-86`) releases it. If the clip is then restored by
  undo at a **different** address, the next chase over that note can start a second copy next to the old
  handle. This is inherited LMMS behaviour (deleting a clip does not cut its notes), and it is not the
  defect this finding describes. I did not fix it here.

Delegation: Haiku was asked to list every `NotePlayHandle::clip()` / `setClip()` use. It verified the
two known sites (`InstrumentTrackNotes.cpp:210` and `:290`) but could not search further, because shell
grep is blocked and it has no fff tools. I finished the search myself with fff. Haiku also ran `feature_check.py` and reported EXIT=0. I re-read the table in `logs/gates-1.log` myself. Sonnet was not used: with no fix to make, there was no test or product change to hand over.
