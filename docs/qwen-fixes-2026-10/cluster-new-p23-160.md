FALSE-POSITIVE

# Cluster new-p23-160: MidiInputTransform dropped retrigger releases the sounding note

new-p23-160: FALSE-POSITIVE

## The finding
A note sounds on key K. A second note-on for K on the same channel is then dropped, because the
key range or channel filter changed in between. The finding says the note-off of that dropped
note-on then resets `held` and releases the note that is sounding, so the original note "cuts
early". The suggested fix is to track the dropped state separately so that this note-off is
swallowed.

## Why it is not a defect (file:line evidence, this branch)
1. **The track itself keeps one note per key, and its first note-off releases that note.**
   - `src/tracks/InstrumentTrack.cpp:599`: a note-on starts a note only when
     `m_notes[event.key()] == nullptr`. A second note-on for a key that is already sounding is
     ignored.
   - `src/tracks/InstrumentTrack.cpp:530-545` (`releaseLiveNote`): the first note-off for a key
     releases `m_notes[key]` and clears the slot.

   So with no transform at all, or with a retrigger the transform lets through, the sequence
   on K → on K → off K already releases the sounding note at the first note-off. The transform's
   behaviour after a *dropped* retrigger (`src/core/MidiInputTransform.cpp:98-102` leaves `held` at
   the sounding key; `:112-127` `follow()` sends the first note-off to that key and resets it) is
   exactly the same. Dropping the retrigger changes nothing about when the note ends.
2. **MIDI gives no way to tell the two note-offs apart.** Both are (channel, key) note-offs.
   Nothing marks the second one as belonging to the dropped note-on, so "the dropped note's
   note-off" cannot be identified. The first note-off for a sounding key is that note's release,
   which is the convention `releaseLiveNote` follows.
3. **The suggested fix would bring back a hanging note.** If the next note-off were swallowed as
   "the dropped one's", any source that sends one note-off for a retriggered key would leave the
   note sounding for ever. Examples are a keyboard sending a redundant note-on, or two merged
   sources. The comment at `src/core/MidiInputTransform.cpp:100-101` ("must not overwrite the key a
   sounding one was given, or that note's note-off would be dropped with it and the note would
   hang") records that this guard was added on purpose, in commit 57980beef4 (0.5.0 round 6), to
   prevent exactly that hang. The guard puts "the sounding note always gets released" ahead of
   "a retrigger keeps the note alive". That trade is correct, and it is consistent with the track.
4. A dropped note-on on a *different* channel cannot touch the sounding note. `heldFor()`
   (`src/core/MidiInputTransform.cpp:84-90`) keys its slot by incoming (channel, key).

## What was changed
Nothing in product code or tests: this commit adds only this report. No regression test was
added, because there is no defect for one to catch. The behaviour the finding describes is the
intended contract, shown above.

## Commands and EXIT codes
See `## Gates` and `## Self-check` below, copied from the logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-160.r1/logs/`.

## Gates
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-160 > .../logs/gate-1.log 2>&1; echo EXIT=$?` gave **EXIT=0**:
  fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity and file-length all PASS, and the line reads `RESULT: PASS`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py ... new-p23-160 > .../logs/submit-1.log 2>&1` (run before
  the commit) gave EXIT=1. Its only FAILs were "nothing committed" and "working tree clean";
  the commit that carries this report resolves both. The re-run after the commit is in
  `logs/submit-2.log`.

## Self-check
- **Regression test fails without the fix and passes with it:** not applicable. The verdict is
  FALSE-POSITIVE, so no product change and no regression test were made, and there is nothing to
  revert. No build or ctest run was needed, and none was made.
- **Deterministic test:** not applicable, because no test was added. No test was changed, so no
  skip was added.
- **Fix at the cause and complete, callers and siblings checked:** nothing was changed. The
  siblings were checked for the verdict instead. `noteOn()` (`src/core/MidiInputTransform.cpp:92-110`),
  `follow()` (`:112-127`) and `heldFor()` (`:84-90`) are the transform's paths. The consumers are
  `InstrumentTrack::handleInputTransform` (`src/tracks/InstrumentTrackNotes.cpp:155-168`), the
  track's note-on (`src/tracks/InstrumentTrack.cpp:599`) and `releaseLiveNote`
  (`src/tracks/InstrumentTrack.cpp:530-545`). All of them agree on one sounding note per key,
  released by the first note-off.
- **No collateral damage:** there is no product change, so saved projects and every caller are
  unaffected.
- **FALSE-POSITIVE evidence:** `src/tracks/InstrumentTrack.cpp:599` (a retrigger on a sounding
  key is ignored), `src/tracks/InstrumentTrack.cpp:530-545` (the first note-off releases the
  key), and `src/core/MidiInputTransform.cpp:98-102` (the deliberate anti-hang guard from commit
  57980beef4). See "Why it is not a defect" above for the full argument.

Delegation: Haiku ran the feature_check gate and reported its table (I verified it against
`logs/gate-1.log`). Sonnet and DeepSeek were not used. The verdict needed only reading code
(three functions), and there was no test or fix to write.

## Other findings
- There is a related but separate edge case, which I did not fix here. A transform with
  transpose or scale snap can map two *different* input keys onto the same output key: input 60
  plays as 62 while input 62 is also played. The second note-on is then ignored by the track
  (`InstrumentTrack.cpp:599`), and whichever note-off arrives first releases the shared output
  key. This is the track's one-note-per-key rule again, so it is probably intended, but nobody
  has confirmed that.
