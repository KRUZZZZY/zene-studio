ALREADY-FIXED

# Cluster new-p10-397-port: SF2 can schedule repeated note-offs for a released note

Port of the accepted branch `bugs/qwen-new-p10-397` (`39a533f4c5`,
"test(sf2): pin the released-note note-off to one hand-off") onto the current
line. The finding describes the SF2 player's released-note branch queuing a
second note-off for a note that was already released, so that `noteOff()`
lowered the shared per-pitch count twice and sent the synth's note-off while
another note of the same pitch was still held.

## Verdict: ALREADY-FIXED on this branch

The defect was in the pre-rewrite player and is still present in the frozen
upstream reference copy, but the product player on this branch already guards
the released-note note-off. No product file was changed in this unit; the port
adds the accepted regression test that pins the behaviour down.

### Code evidence

| What | Where | Fact |
|---|---|---|
| The released-note branch | `plugins/Sf2Player/Sf2Player.cpp:1032-1043` | After a note is released (and sustain is up), it reads the slot and generation and checks `noteOffSent`. |
| The guard | `plugins/Sf2Player/Sf2Player.cpp:1038-1042` | `if( !slot->data.noteOffSent.load( std::memory_order_acquire ) && publishNoteEvent( _n, slot, generation, _n->framesBeforeRelease(), false ) ) { slot->data.noteOffSent.store( true, std::memory_order_release ); }` — the note-off is handed over once, and `noteOffSent` is set only after the bounded queue accepted it. |
| The count rises once | `plugins/Sf2Player/Sf2Player.cpp:1126` | `m_notesRunning[ n->midiNote ].fetch_add(1, ...)` is in `noteOn()`, called once per started note. |
| The count falls once per note-off | `plugins/Sf2Player/Sf2Player.cpp:1162-1172` | `noteOff()` sets `noteOffSent`, decrements the pitch count once (`fetch_sub(1)`), and calls `fluid_synth_noteoff()` only when the last note of the pitch is gone; it also sets `noteOffDone`. |
| Slot reuse resets the guard | `plugins/Sf2Player/Sf2Player.cpp:885` | `acquirePluginDataSlot()` clears `slot.data.noteOffSent = false` for the new claim. |
| Teardown overrides the guard | `plugins/Sf2Player/Sf2Player.cpp:1556-1578` | `deleteNotePluginData()` sets `noteOffSent = true` when it takes over a started note (`noteOnDone && !noteOffDone`), then sends either the standalone note-off or the bounded per-pitch fallback count; a queued slot event is dropped by the generation check at `:1406-1414`. |
| The header state | `plugins/Sf2Player/Sf2Player.h:168-171` | `noteOffSent`, `noteOffDone` (and `noteOnDone`) are atomics in `Sf2PluginData`. |
| The unguarded pre-fix shape | `tests/reference/Sf2Player/Sf2Player.cpp:690-699` and `:772-785` | The reference player appends the released handle to `m_playingNotes` on every released period with no `noteOffSent` check, and its `noteOff()` lowers `m_notesRunning` for each queued entry. This is the frozen reference copy, not product code. |
| Provenance | `git merge-base --is-ancestor 370df75734 HEAD` → `EXIT=0`; `git log -S'noteOffSent.load( std::memory_order_acquire )' -- plugins/Sf2Player/Sf2Player.cpp` → only `370df75734` | The guard has been on this line since the realtime note-tracking rewrite. |

### Siblings checked

Every path that publishes a note event or lowers the per-pitch count was
walked: note-on (`publishNoteEvent(..., true)`, `plugins/Sf2Player/Sf2Player.cpp:1021`)
releases its slot and retries when the queue is full; the released note-off
(the guarded branch at `:1038`); the same-period note-on followed by note-off
in the render loop (`:1425-1451`), whose `noteOff()` stores `noteOffSent` before
the next note stage; the standalone teardown event and its full-queue fallback
(`:1565-1577`, applied at `:1438-1446` or `:1481-1500`); and the sustain-pedal
variant, which publishes nothing. `GigInstrument::playNoteImpl()`
(`plugins/GigPlayer/GigPlayer.cpp:520-560`) has no released-note branch; its
note-off runs through its slot release pass, so the same unguarded pattern is
not present there.

## Regression (`tests/src/plugins/Sf2PlayerNoteOffTest.cpp`)

New file, ported from `39a533f4c5`. Case
`Sf2PlayerNoteOffTest::aReleasedNoteQueuesOneNoteOff()`:

1. loads the tree's SoundFont through the product's own plugin module and
   renders one period so the render stage adopts the synth;
2. plays two held notes of the same key through the note stage and render
   stage and reads the player's own counter through `runningNotesForTest`:
   two;
3. releases the second note on the handle and runs one more period: one
   note-off reaches the render stage and the count is one;
4. plays the released note through four more periods: a player without the
   guard would lower the count again; the test requires the count to stay one.

The case is deterministic: every call runs on the test thread through
`Instrument::playNote()` and `Instrument::play()`; `NotePlayHandle::noteOff()`
sets the release directly; the count is read through the direct-connection
seam `runningNotesForTest`; the audio device is stopped in `initTestCase`; no
sleep, timer, thread or wall-clock timing is used. It is registered only where
`TARGET sf2player` exists (`tests/CMakeLists.txt`, `if(NOT TARGET sf2player)
list(REMOVE_ITEM LMMS_TESTS src/plugins/Sf2PlayerNoteOffTest.cpp)`), so builds
without FluidSynth do not register it, and the test has no runtime skip. It is
registered in `tests/fork-sources.txt` and `tests/all-sources.txt`.

### RED proof (guard removed)

The temporary product change was the removal of the guard in the released-note
branch (`plugins/Sf2Player/Sf2Player.cpp:1038-1042`), saved as
`logs/fix.patch`. With it applied, the target was rebuilt and the case failed
with the expected double decrement; `git apply -R logs/fix.patch` restored the
branch and the case passed again.

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-397-port.r2/logs/`.
ctest commands ran from `build/tests`.

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| Baseline build with registration | `cmake --build build --target zene -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 | `build-1.log` |
| Build new regression target | `cmake --build build --target Sf2PlayerNoteOffTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | 0 | `build-2.log` |
| GREEN on the branch player | `ctest -R '^Sf2PlayerNoteOffTest$' --output-on-failure > .../logs/test-1-green.log 2>&1; echo EXIT=$?` | 0 | `test-1-green.log`, 1/1 passed |
| Save guard-removal patch | `git diff -- plugins/Sf2Player/Sf2Player.cpp > .../logs/fix.patch; echo EXIT=$?` | 0 | `fix.patch` (19 lines of product diff before reverse) |
| Build with guard removed | `cmake --build build --target Sf2PlayerNoteOffTest -j4 > .../logs/build-3-red.log 2>&1; echo EXIT=$?` | 0 | `build-3-red.log` |
| RED | `ctest -R '^Sf2PlayerNoteOffTest$' --output-on-failure > .../logs/test-2-red.log 2>&1; echo EXIT=$?` | **8** | `test-2-red.log`: `FAIL! : Sf2PlayerNoteOffTest::aReleasedNoteQueuesOneNoteOff() Compared values are not the same / Actual (fixture.runningNotes()): -3 / Expected (1) : 1 / Loc: [../../tests/src/plugins/Sf2PlayerNoteOffTest.cpp(112)]`, 0% passed |
| Restore guard | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-397-port.r2/logs/fix.patch; echo EXIT=$?` | 0 | product file clean again |
| Build restored | `cmake --build build --target Sf2PlayerNoteOffTest -j4 > .../logs/build-4-green.log 2>&1; echo EXIT=$?` | 0 | `build-4-green.log` |
| GREEN after restore | `ctest -R '^Sf2PlayerNoteOffTest$' --output-on-failure > .../logs/test-3-green.log 2>&1; echo EXIT=$?` | **0** | `test-3-green.log`, 100% passed |
| Build sibling family | `cmake --build build --target MidiHandoffQueueTest Sf2PlayerRealtimeTest Sf2PlayerNoteVoiceTest -j4 > .../logs/build-5-family.log 2>&1; echo EXIT=$?` | 0 | `build-5-family.log` |
| Sibling family | `ctest -R '^(Sf2PlayerRealtimeTest\|Sf2PlayerNoteVoiceTest\|Sf2PlayerNoteOffTest\|MidiHandoffQueueTest)$' --output-on-failure > .../logs/test-5-family.log 2>&1; echo EXIT=$?` | 0 | `test-5-family.log`, 4/4 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-397-port > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | 0 | `feature-check-1.log`, all PASS |

The first family attempt (`test-4-family.log`, EXIT=8) was not a test failure:
the three existing sibling executables had not been built in this configured
tree yet (`Unable to find executable` / `Not Run`). They were built with
`build-5-family.log` and the family rerun passed (`test-5-family.log`, EXIT=0).

### Gate table (`feature-check-1.log`)

```
feature-check kads-new-p10-397-port (base 1175fb927, 4 changed files; logs in .../build/feature-check)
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

A second gate run after this report was registered in `tests/fork-sources.txt`
(5 changed files) is `feature-check-2.log`, **EXIT=0**, with the same all-PASS
table.

### Re-verification on the merged branch (this session)

After the branch merged `050/m0-train-81` as `e3f42ea031`, the proof was rerun
with fresh logs:

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| Build regression target | `cmake --build build --target Sf2PlayerNoteOffTest -j4 > .../logs/build-6-green.log 2>&1; echo EXIT=$?` | 0 | `build-6-green.log` |
| GREEN on the branch player | `ctest -R '^Sf2PlayerNoteOffTest$' --output-on-failure > .../logs/test-6-green.log 2>&1; echo EXIT=$?` | 0 | `test-6-green.log`, 1/1 passed |
| Save guard-removal patch | `git diff -- plugins/Sf2Player/Sf2Player.cpp > .../logs/fix.patch; echo EXIT=$?` | 0 | `fix.patch`, same guard removal |
| Build with guard removed | `cmake --build build --target Sf2PlayerNoteOffTest -j4 > .../logs/build-7-red.log 2>&1; echo EXIT=$?` | 0 | `build-7-red.log`, rebuilt `libsf2player.so` |
| RED | `ctest -R '^Sf2PlayerNoteOffTest$' --output-on-failure > .../logs/test-7-red.log 2>&1; echo EXIT=$?` | **8** | `test-7-red.log`: `Actual (fixture.runningNotes()): -3 / Expected (1) : 1 / Loc: [...Sf2PlayerNoteOffTest.cpp(112)]`, 0% passed |
| Restore guard | `git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 | product file clean again |
| Build restored | `cmake --build build --target Sf2PlayerNoteOffTest -j4 > .../logs/build-8-green.log 2>&1; echo EXIT=$?` | 0 | `build-8-green.log`, rebuilt `libsf2player.so` |
| GREEN after restore | `ctest -R '^Sf2PlayerNoteOffTest$' --output-on-failure > .../logs/test-8-green.log 2>&1; echo EXIT=$?` | **0** | `test-8-green.log`, 100% passed |
| Rebuild sibling family | `cmake --build build --target Sf2PlayerRealtimeTest Sf2PlayerNoteVoiceTest MidiHandoffQueueTest -j4 > .../logs/build-9-family.log 2>&1; echo EXIT=$?` | 0 | `build-9-family.log` |
| Sibling family | `ctest -R '^(Sf2PlayerRealtimeTest\|Sf2PlayerNoteVoiceTest\|Sf2PlayerNoteOffTest\|MidiHandoffQueueTest)$' --output-on-failure > .../logs/test-11-family.log 2>&1; echo EXIT=$?` | 0 | `test-11-family.log`, 4/4 passed |
| Gates | `python3 .../feature_check.py <worktree> > .../logs/feature-check-4.log 2>&1; echo EXIT=$?` | 0 | `feature-check-4.log`, all PASS |

The first sibling run this session (`test-9-family.log`, `test-10-realtime.log`,
EXIT=8) hit a segfault in the stale pre-merge `Sf2PlayerRealtimeTest` binary;
rebuilding the three sibling targets (`build-9-family.log`) and rerunning
(`test-11-family.log`) passed all 4 tests. The regression target itself had
already been rebuilt before that run.

## Self-check

- **Regression test fails with the product change reverted and passes with
  it.** With the guard removed (`git diff` saved to `logs/fix.patch`), rebuilt
  with `build-3-red.log` EXIT=0, `ctest -R '^Sf2PlayerNoteOffTest$'` was
  **EXIT=8** (`test-2-red.log`), `Actual (fixture.runningNotes()): -3` vs
  `Expected (1) : 1` at line 112. After `git apply -R logs/fix.patch` EXIT=0,
  rebuild (`build-4-green.log`) EXIT=0 and the same test EXIT=0
  (`test-3-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** All
  calls are synchronous on the test thread through the instrument's public
  note/render stages, release is set directly on `NotePlayHandle`, and the
  player counter is read through the direct-connection `runningNotesForTest`
  seam. No timer, sleep, thread or real audio device is active
  (`audioDev()->stopProcessing()` in `initTestCase`).
- **The fix is at the cause and complete.** The branch already has the cause
  guard at `plugins/Sf2Player/Sf2Player.cpp:1038-1042`, and all publishers and
  decrement paths were checked (see "Siblings checked"). No product file was
  modified; the port only adds the regression and its registration.
- **No collateral damage.** The commit changes no product source, so old
  projects and saved data load exactly as before, no limit or check was added,
  and behaviour outside the bug is unchanged. The test registers only where
  `sf2player` exists, so FluidSynth-less builds are not failed.
- **ALREADY-FIXED evidence.** `plugins/Sf2Player/Sf2Player.cpp:1038-1042` is
  the `noteOffSent` guard, introduced by ancestor commit `370df75734`
  (`git merge-base --is-ancestor 370df75734 HEAD` EXIT=0), while
  `tests/reference/Sf2Player/Sf2Player.cpp:690-699` and `:772-785` show the
  unguarded reference shape. The RED run above reproduces the exact double
  decrement on demand (`-3` vs `1`) when the guard is removed, and the restored
  guard passes.
- **Realtime, undo and commands.** Nothing new runs on the audio thread: no
  product code changed in this session, and the test only calls existing
  product paths on its own thread. No undo step or control command was added.

## Other findings

- None from this unit. The existing guard keeps the per-pitch count from going
  negative; if a future path ever publishes a second note-off, `noteOff()` at
  `plugins/Sf2Player/Sf2Player.cpp:1165` still trusts the count and would wrap
  silently (the RED run reached `-3`). Not changed here because it is outside
  this finding and the guard makes it unreachable today.
