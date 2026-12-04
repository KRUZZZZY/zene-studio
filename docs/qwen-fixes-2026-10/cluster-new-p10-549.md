FIXED

# cluster new-p10-549 — invalid note identities were silently retargeted

## Finding / decision: REAL
`plugins/ClapEffect/ClapHostNotes.cpp` (pre-fix lines 95-96, 108-109, 119-120, 276, 291-292) clamped the
channel with `std::min<int>(channel, 15)` and the key with `std::clamp<int>(key, 0, 127)` in
`setNoteOn`, `setNoteOff`, `setNoteChoke`, `setNoteExpression` (channel) and `setNoteParamMod`. Channel 16 became
15, key -1 became 0 and key 128 became 127, so a different valid note was queued. The same file already refuses a NaN
velocity and counts it (`setNoteOn`, cluster new-p10-548); `ClapHost.h:205-207` documents "refuses the event ... and
counts the refusal", so refusing an unaddressable identity follows the existing contract.

## Fix
- `ClapHostNotes.cpp`: anonymous-namespace `isValidNoteIdentity(channel, key, wildcardKey)` (channel 0..15, key 0..127;
  key -1 accepted only for `setNoteExpression`, where -1 means "every note on the channel", used by
  `ClapInstrument.cpp` for MPE pressure/CC74) and `countRefusedNote()` (the same `notesDropped` + `recordDrop()` used by
  the NaN refusal). `setNoteOn`, `setNoteOff`, `setNoteChoke`, `setNoteExpression`, `setNoteParamMod` refuse an invalid
  identity before queueing; the clamps are gone. Nothing allocates, locks or logs (atomic add + existing counter).
  No header change (free helpers), so no header dependants to rebuild.
- `ClapInstrument.cpp` (`handleMidiEvent`): the caller also clamped the channel to 0..15 before calling the host, which
  retargeted the same way; it now passes the channel through so the host refuses an invalid one. MIDI channels from
  LMMS are 0..15, so valid traffic is unchanged.
- A note-off/choke with key -1 is refused too, as the finding asks (the host API's contract is "silence `key`").

## Regression test
`tests/src/plugins/ClapHostTest.cpp` `testInvalidNoteIdentitiesAreRefusedNotRetargeted`: with the instrument fixture,
9 invalid calls (channel 16/255, key -1/128, across on/off/choke/param-mod/expression) must leave `pushed` unchanged,
`dropped` +9, and deliver nothing (fixture eventCount/noteOn/noteOff/choke all 0); then (15, 127) is a valid boundary
note and arrives as channel 15, key 127. No QSKIP; no timing.

## Commands and exit codes (logs in runs/new-p10-549.r1/logs)
- `git diff -- plugins/ClapEffect/ClapHostNotes.cpp plugins/ClapInstrument/ClapInstrument.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0
- RED: `cmake --build build --target ClapHostTest -j4 > build-1.log` EXIT=0; `cd build/tests && ctest -R ClapHostTest --output-on-failure > test-1.log` EXIT=8
  (`testInvalidNoteIdentitiesAreRefusedNotRetargeted` FAILed: `refused.pushed - before.pushed` Actual 9, Expected 0, ClapHostTest.cpp:895; 42 passed, 1 failed)
- `git apply logs/fix.patch` EXIT=0
- GREEN: `cmake --build build --target ClapHostTest -j4 > build-2.log` EXIT=0; `ctest -R ClapHostTest --output-on-failure > test-2.log` EXIT=0
- Family: `cmake --build build --target ClapLoaderErrorTest ClapEffectIntegrationTest ClapBusMapTest ClapInstrumentViewTest zene -j4 > build-3.log` EXIT=0;
  `ctest -R Clap > test-3.log` EXIT=8 only because 4 tests were "Not Run" (ClapNoteQueueTest, ClapTestInstrument{State,EventCount,ActivationCounters}Test:
  their executables were not built; they do not include the changed files). ClapHostTest, ClapBusMapTest, ClapLoaderErrorTest,
  ClapEffectIntegrationTest, ClapInstrumentViewTest passed.
- Gates: `python3 .../feature_check.py <worktree> > gate-1.log` EXIT=0, RESULT: PASS (all 8 rows PASS).

## Other findings
- none.

## Self-check
- **Red/green:** with `fix.patch` reverse-applied the test failed (`ctest -R ClapHostTest` EXIT=8, pushed 9 vs 0, test-1.log); with it applied it passed (EXIT=0, test-2.log). The test builds on the unfixed code (build-1.log EXIT=0) and fails on its behaviour assertion.
- **Deterministic:** no timing or threads; it calls the note entry points directly with fixed invalid identities and drives `process()` synchronously, reading the fixture's own counters.
- **Complete:** all five note entry points in ClapHostNotes.cpp (on, off, choke, expression, param-mod) and the only callers (`ClapInstrument.cpp` handleMidiEvent, whose channel clamp was the same retargeting) were changed. The expression path keeps key -1 (documented "every note on the channel", `ClapHost.h:216-218`, used by ClapInstrument for MPE). `noteIdOf()` is derived from the validated channel/key, so ids stay consistent. Other `setNote*` callers are only in tests and pass valid identities (ClapHostTest.cpp, all channel 0, keys 60-81).
- **Collateral:** valid traffic (channel 0..15, key 0..127) is queued exactly as before; no saved data or project format involves these calls (runtime note queue only). LMMS notes keys are 0..127 and channels 0..15, so no legitimate caller exceeds the limits. Audio thread: only an atomic add and the existing recordDrop, no allocation/lock/log. No control command added.
- **Not-real verdict:** n/a (verdict FIXED).

Delegation: Haiku ran the reverse-apply, red/green builds and ctest runs (steps 1-9 above); I read test-1/2/3 tails and the diff myself.
