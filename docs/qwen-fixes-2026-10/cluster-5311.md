FIXED

# Cluster 5311: MusicXML voice assignment shortened overlapping notes

## Verdict: REAL
`chordsByVoice()` (src/core/ScoreExport.cpp:98 before the fix) gave the n-th length group at each start to voice n, by rank. A note held from tick 0 in voice 1 (48 ticks) was then reused at tick 12 by the chord's second length group, and `laidOut()` (ScoreExport.cpp `chord.length = min(length, next.start - start)`) cut it to 12 ticks. Reproduced by the regression test below (notes 24/48 at tick 0, 12/24/36 at tick 12).

## Fix
`chordsByVoice()` now tracks where each voice stops sounding and puts each length group (shortest first, as before) in the lowest voice that is free at that start; if every voice is busy a new voice is opened. A voice still sounding is never reused, so `laidOut()` no longer cuts a held note. Non-overlapping input (one voice) and the existing mixed-length test (`aChordOfMixedLengthsBecomesVoices`) give the same voices as before.
Behaviour note: overlapping notes that previously were trimmed at the next note of the same voice (e.g. two same-length notes overlapping) now go to an extra voice and keep their length.
Callers: `chordsByVoice` is used only by `voicesOf` (ScoreExport.cpp:134), which feeds `musicXmlOf` (the only public entry, used by clip.export_musicxml and tests). Not realtime code; no commands added.

## Test
`ArrangeToolsTest::aHeldNoteKeepsItsLengthWhenTheChordUnderItChanges` (tests/src/core/ArrangeToolsTestParts1.h, declared in ArrangeToolsTest.cpp).
Order note: I wrote the fix before building the test; the RED run below is the 4b run with the fix reverted.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5311.r1/logs)
- `git diff -- src/core/ScoreExport.cpp > fix.patch && git apply -R fix.patch` EXIT=0
- `cmake --build build --target ArrangeToolsTest -j4 > build-1.log` EXIT=0
- `cd build/tests && ctest -R ArrangeToolsTest --output-on-failure > test-red-1.log` EXIT=8: `FAIL! : ArrangeToolsTest::aHeldNoteKeepsItsLengthWhenTheChordUnderItChanges() ... (C4 should last 24 ticks)`, Totals 27 passed, 1 failed
- `git apply fix.patch` EXIT=0
- `cmake --build build --target zene ArrangeToolsTest -j4 > build-2.log` EXIT=0
- `ctest -R ArrangeToolsTest --output-on-failure > test-green-1.log` EXIT=0 (100% passed, whole ArrangeToolsTest family incl. the existing score tests)
- `python3 feature_check.py <worktree> > gates-1.log` EXIT=0, RESULT: PASS (all 8 gates)

## Self-check
- Verdict backed by a failing run without the fix and a passing run with it (above).
- Red/green: test-red-1.log EXIT=8 with the fix reverted (this test fails, 27 others pass); test-green-1.log EXIT=0 with it.
- Deterministic: the test builds a MidiClip with fixed tick values (0/12 starts, 12-48 lengths) and inspects the MusicXML string; no timers, threads or sleeps.
- Complete: the only caller of `chordsByVoice` is `voicesOf` (ScoreExport.cpp:134); `laidOut`, `writeMeasures` and `writeVoices` take any number of voices and are unchanged. Voice 1 is still the shortest-length/free voice, so single-voice scores are identical.
- Collateral: nothing saved or loaded; this is export-only output. No limit added. Overlapping input that was trimmed before now gets an extra voice (stated above).
- Verdict is FIXED, so no code-reference item applies.
- Not run: other test families that call `musicXmlOf` (only ArrangeToolsTest does, per search). Local TSan n/a; no threads touched.

Delegation: none. Haiku was unavailable (plan limit) and the edits, builds and runs were small enough to do directly; DeepSeek not used.
