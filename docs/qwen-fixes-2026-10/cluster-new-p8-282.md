FALSE-POSITIVE

# Cluster new-p8-282: "Repeated notes on one key reuse the same CLAP note ID"

Finding: `plugins/ClapEffect/ClapHostNotes.cpp` gives two overlapping note-ons on the same channel and key
the same `note_id`, so per-note modulation and note-off targeting "cannot distinguish the voices".

## Verdict: FALSE-POSITIVE

The id really is `channel * 128 + key`. But the host never sends two overlapping note-ons on one
(channel, key), and every caller addresses a voice by (channel, key). So there is no second voice for
a unique id to tell apart. The shared id is the documented MX-120 contract, not a defect.

## Evidence (file:line, read this session)

1. **The id is per key by design, and documented.**
   - `plugins/ClapEffect/ClapHostNotes.cpp:209-215`: `noteIdOf()`. The comment says: "A retriggered key
     reuses its id, exactly as key addressing does."
   - `docs/KNOWN-LIMITATIONS.md:2872`: "CLAP note events now carry `note_id = channel × 128 + key`
     instead of -1."
2. **Overlapping note-ons on one key never reach the plug-in.** The only producer of note-on and
   note-off for a CLAP instrument is `ClapInstrument::handleMidiEvent`
   (`plugins/ClapInstrument/ClapInstrument.cpp:277-289`). It is fed by `InstrumentTrack::sendNoteOn`
   and `sendNoteOff` (`src/tracks/InstrumentTrack.cpp:707,711`).
   - `src/tracks/InstrumentTrackNotes.cpp:335-339`: when a key is already sounding, the previous
     voice gets a `MidiNoteOff` on its own channel before the new `MidiNoteOn` is sent. The plug-in
     sees note-off(X) and then note-on(X), never two held voices with id X.
   - `src/tracks/InstrumentTrackNotes.cpp:355-371`: only the last running note-off on a key reaches
     the instrument, so no extra note-off has to pick between voices.
   - Live MIDI note-on and note-off are taken by note play handles (`src/tracks/InstrumentTrack.cpp:566-582`,
     `eventHandled = true`). They come back through `processOutEvent`, then `sendNoteOn`. They never
     fall through to the instrument at `InstrumentTrack.cpp:663`.
   - Other `setNoteOn`/`setNoteOff` callers: the fff search for `setNoteOn(` / `setNoteOff(` outside
     the vendored Carla tree found only `ClapInstrument.cpp` and `tests/src/plugins/ClapHostTest.cpp`.
3. **Every addressing API is (channel, key), so a per-note-on id could not be targeted.**
   - `plugins/ClapEffect/ClapHost.h:206-208`: `setNoteOn` and `setNoteOff` take channel and key only.
   - `plugins/ClapEffect/ClapHostNotes.cpp` `setNoteParamMod(channel, key, ...)` and
     `setNoteExpression(channel, key, ...)` take the same.
   - The per-voice modulator that drives them keys a voice by (track, channel, key):
     `src/tracks/InstrumentTrackNotes.cpp:413-417` (`noteVoiceChanged`). Its contract is stated at
     `tests/src/core/InstrumentRoutingTest.cpp:253`: "MX-120: one voice per (track, channel, key); a
     retrigger restarts it".
   - The host does not consume the plug-in's `CLAP_EVENT_NOTE_END`. The fff search outside
     `plugins/CarlaBase/` found no use of it, so nothing on the host side needs ids per note-on.
4. **The CLAP contract matches this model.** `plugins/CarlaBase/carla/source/includes/clap/events.h:68-69`
   says "CLAP assumes that the host will allocate a unique voice on NOTE_ON event for a given port,
   channel and key." `events.h:118-121` says choke and end events match active notes by key and channel.
   `events.h:125` says `note_id` is optional (`-1 if unspecified`).
5. **A test already covers the retrigger behaviour, and it passes.**
   `tests/src/tracks/InstrumentTrackRenderPathTest.cpp:343` `runningNotesOnOneKeyKeepTheirCount`:
   two note-ons on key 60 give `noteOffs() == 1` (the retrigger released the first). The first
   note-off sends nothing; the second sends the one release.

A plug-in can keep the released voice in its release tail with the same id as the new voice. A
per-note modulation sent after a retrigger then also reaches that tail. That is exactly what key
addressing does, and the design comment (item 1) chose it on purpose. Changing it is a design
change to the MX-120 contract and to the documented note-id format. It is not a fix for this
finding's claim of overlapping note-ons.

## Commands run (EXIT codes from this session)

- `cmake --build build --target InstrumentTrackRenderPathTest -j4 > .../logs/04-build-renderpath.log 2>&1; echo EXIT=$?` gave `EXIT=0`.
- `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure > .../logs/05-ctest-renderpath.log 2>&1; echo EXIT=$?`
  gave `EXIT=0`, "100% tests passed out of 1".
- `python3 -I /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/03-feature-check.log 2>&1; echo EXIT=$?`
  gave `EXIT=0`. Every row (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length) is PASS. RESULT: PASS.

(`.../logs` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-282.r1/logs`.)

No product code changed, so there is no regression test and no red/green run: there is no defect to
reproduce. The only change is this report.

Delegation: Haiku searched for an existing ordering test for same-key overlap. It found none with an
order assertion, and pointed to `runningNotesOnOneKeyKeepTheirCount`. It also ran the feature_check gate
(`03-feature-check.log`, EXIT=0). I built and ran the test myself (logs 04 and 05). Sonnet was unavailable
this session. DeepSeek was not used, because nothing mechanical needed editing.

## Self-check

- **The regression test fails without the product change and passes with it:** not applicable. The
  verdict is FALSE-POSITIVE and no product file changed (the commit holds only this report), so there
  is no fix to revert. The existing test covering the behaviour passes: `ctest -R
  InstrumentTrackRenderPathTest` EXIT=0 (log 05).
- **The test is deterministic:** `runningNotesOnOneKeyKeepTheirCount` calls `processOutEvent` directly
  with fixed `TimePos(0)` and offset 0, and counts on a probe instrument. It uses no timers, sleeps or
  threads.
- **The fix is at the cause and complete:** no fix was made. Every producer of CLAP note events was
  checked: `ClapInstrument.cpp:277-289`, which is fed only by `sendNoteOn` and `sendNoteOff`
  (`InstrumentTrack.cpp:707,711`). Keyswitches (`InstrumentTrackNotes.cpp:251,259`) are not played
  notes. Live MIDI goes through note play handles (`InstrumentTrack.cpp:566-582`).
- **No collateral damage:** no product code, saved data or limits changed.
- **The code or contract behind FALSE-POSITIVE:** `ClapHostNotes.cpp:209-215` (the design comment),
  `KNOWN-LIMITATIONS.md:2872`, `InstrumentTrackNotes.cpp:335-339` and `355-371` (retrigger releases
  first; one release per key), `InstrumentRoutingTest.cpp:253` (MX-120: one voice per (track, channel,
  key)), and CLAP `events.h:68-69`.

## Other findings

- No test asserts the ORDER of note-off before note-on on a retrigger. `LockWatchingInstrument` in
  `InstrumentTrackRenderPathTest.cpp` counts the events but does not record their sequence.
  The order is visible in the code (`InstrumentTrackNotes.cpp:335-339`). A sequence probe would lock it in.
