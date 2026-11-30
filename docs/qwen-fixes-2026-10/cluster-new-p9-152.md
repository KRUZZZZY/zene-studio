ALREADY-FIXED

# Cluster new-p9-152 - erasing a GIG note skipped the next note for one block

The finding describes `plugins/GigPlayer/GigPlayer.cpp` (historical lines 392-400): after
`it = m_notes.erase( it )` the `for` loop incremented `it` again, so the note that moved into
the erased position was skipped for that period; a note started in that period stayed in
`GigState::KeyDown` and its onset slipped by one audio block.

That was a real defect. It is fixed on this branch by the note/voice pool port (`ffe21f4714`,
cluster new-p9-149-port), which removed the erase-based note list entirely: the erase/increment
shape no longer exists in the plugin. Round 1 of this job added a regression test for it; round 2
removes the three `QSKIP` lines the external check flagged as weakening, so the test now asserts
unconditionally wherever it is built (see "The round-2 change" below).

## Where the reported code was, and what replaced it

- The finding's line numbers match the frozen pre-migration copy
  `tests/reference/GigPlayer/GigPlayer.cpp:394` (`it = m_notes.erase( it );` inside the
  `for (...; ++it)` at `:388`). That file is the part-C reference source (base commit
  `4ac5c3e38`, see `tests/reference/extract-reference-sources.sh`), not product code; it is
  compiled only into `partc_ref_gigplayer` for the sample-exact comparison, so it keeps the old
  shape on purpose.
- In the product file the same loop was at `ffe21f4714^:plugins/GigPlayer/GigPlayer.cpp:388`
  (`for( QList<GigNote>::iterator it = m_notes.begin(); it != m_notes.end(); ++it )`) with
  `:446` `it = m_notes.erase( it );`, and the sibling per-note sample loop had the same defect:
  `:423` `for (auto sample = it->samples.begin(); ...; ++sample)` with `:434`
  `sample = it->samples.erase( sample );`.
- `git log -S 'm_notes.erase' -- plugins/GigPlayer/GigPlayer.cpp` prints
  `ffe21f4714 port(gigplayer): the audio callback neither locks nor waits for a GIG file load
  (cluster new-p9-149-port)` as the commit that removed it, and
  `git merge-base --is-ancestor ffe21f4714 HEAD` exited 0, so the removal is on this branch.
- The walk that replaced it, `plugins/GigPlayer/GigPlayer.cpp:953-975`:
  - `:956` `const std::uint32_t nextSlot = noteSlot( slotIndex ).orderNext;` is read before
    anything can release the slot;
  - `:967-971` releases a note whose samples belong to a replaced file state, `:1069-1072`
    releases a completed note (or one whose voices all ended), and both continue the walk with
    the captured `nextSlot` (`:1074` `slotIndex = nextSlot;`);
  - `GigInstrument::releaseNote` (`:688-707`) unlinks the slot from the intrusive order at
    `:701`; `removeFromNoteOrder` (`:775-794`) patches the neighbours (`:780`, `:788`) and
    re-points the head/tail (`:784`, `:792`), so the note that takes the erased note's place is
    exactly `nextSlot`, processed in the same period.
- Siblings checked: `clearNotes` (`:896-902`) always releases `m_noteOrderHead`, so it cannot
  skip; the render walk (`:1078`) re-reads `m_noteOrderHead` each step; the per-voice walk
  (`:1045-1062`) captures `nextVoice` at `:1047` before `releaseVoiceOfNote` (`:843-868`) at
  `:1059`, so the historical sample-erase defect cannot come back either.

## The round-2 change: no skip in the regression test

The external check (`kads_submit_extra.py`, weakening rule) flagged the three `QSKIP` calls that
round 1's test copied from its neighbours. The slot no longer skips at all:

- `tests/src/plugins/PluginPortsMigrationTest.cpp:1086-1091` declares the slot inside
  `#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)`, and `:4002-4087` defines it
  under the same condition. That is the build-time form of the two conditions the rest of the
  suite tests at run time: the harness module exists (`PART_C_MIGRATED_gigplayer`), and a test
  host can load a plugin module (`testHostCanLoadPluginModules()` is false only under
  `Q_OS_WIN`, `:674-681`). The repo already declares slots this way
  (`tests/src/core/ControlSampleStereoTest.cpp:342`, `#ifndef Q_OS_WIN`).
- The missing-fixture case is an assertion, not a skip:
  `:4016-4017` `QVERIFY2(QFileInfo::exists(fixture), "tests/data/gigproof/dc.gig is missing
  from the checkout")`; the fixture is tracked in git.
- Where the slot is built - this box, and any Linux/macOS build with libgig - it runs and
  asserts unconditionally: `Totals: 3 passed, 0 failed, 0 skipped` in `test-1-green.log` and
  `test-3-green.log`.
- The check now passes: `python3 .../kads_submit_extra.py --worktree <worktree>` printed
  `kads_submit_extra: weakening, registration and ratchet checks pass against base 3436a808b6`,
  `EXIT=0` (`extra-1.log`). The cumulative diff against the base adds no `QSKIP`, `QEXPECT_FAIL`
  or `GTEST_SKIP` line in any `tests/` file.

## Regression test

`PluginPortsMigrationTest::gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod`
(declared at `:1086-1091`, implemented at `:4002-4087`).

Scenario, all driven by direct calls (no timer, thread, sleep or injected clock): load
`tests/data/gigproof/dc.gig` (constant level), start note A and render one period, then call the
`openFile` slot again so a second file state is published - the walk therefore releases A in the
next period - start note B after the publication, and render two periods. The oracle is the
energy of the period that releases A: with the erase/increment shape it is exactly 0 (A is gone
and B was skipped), on the branch it carries B's onset. Frames come from
`Engine::audioEngine()->framesPerPeriod()`; `initTestCase` fixes the engine at 44100 Hz / 256
frames.

- GREEN on the branch: `test-1-green.log` (`PASS`, `Totals: 3 passed, 0 failed, 0 skipped`),
  `EXIT=0`. Re-run on the restored build after the RED experiment: `test-3-green.log`
  (`PASS ... Totals: 3 passed, 0 failed, 0 skipped`), `EXIT=0`.
- RED with the historical advance reintroduced: `git apply logs/reintroduce-skip.patch` adds the
  old `it = erase(it); ++it` advance to the two release sites; rebuilt, `test-2-red.log` gives
  `FAIL!  : ... 'releasePeriod > 1e-4' returned FALSE. (the note that followed the released
  note was skipped for one period: the release period rendered 0, the next period rendered
  111.60879)`, `EXIT=1`.
- Procedure step 4b has nothing to reverse here, because this job changed no product file:
  `git diff -- plugins/GigPlayer/GigPlayer.cpp plugins/GigPlayer/GigPlayer.h > logs/fix.patch`
  exited 0 and wrote 0 bytes, and `git apply -R logs/fix.patch` exited 128
  (`error: No valid patches in input`). The reintroduction above is the substitute proof, with
  its own patch, build log and test log.

## Commands and exit codes (this round)

`logs/` below is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-152.r2/logs`.

| Command (run in the worktree root unless stated) | Result |
| --- | --- |
| `cmake --build build --target PluginPortsMigrationTest gigplayer -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | EXIT=0 |
| in `build/tests`: `./PluginPortsMigrationTest gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod > logs/test-1-green.log 2>&1` | EXIT=0, PASS, `Totals: 3 passed, 0 failed, 0 skipped` |
| `git apply logs/reintroduce-skip.patch` (scratch reintroduction of the historical advance) | EXIT=0 (`--check` EXIT=0) |
| `cmake --build build --target gigplayer -j4 > logs/build-2-skip.log 2>&1` | EXIT=0 |
| in `build/tests`: `./PluginPortsMigrationTest gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod > logs/test-2-red.log 2>&1` | EXIT=1, FAIL (`the release period rendered 0`) |
| `git apply -R logs/reintroduce-skip.patch` (restore the branch code) | EXIT=0 |
| `cmake --build build --target gigplayer -j4 > logs/build-3-restore.log 2>&1` | EXIT=0 |
| in `build/tests`: `./PluginPortsMigrationTest gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod > logs/test-3-green.log 2>&1` | EXIT=0, PASS |
| in `build/tests`: `ctest -R PluginPortsMigrationTest --output-on-failure > logs/test-4-family.log 2>&1` | EXIT=8; `Totals: 96 passed, 4 failed, 2 skipped` (the 4 are the pre-existing gaps below; the 2 skips are the pre-existing SF2 ones) |
| `git diff -- plugins/GigPlayer/GigPlayer.cpp plugins/GigPlayer/GigPlayer.h > logs/fix.patch` | EXIT=0, 0-byte patch |
| `git apply -R logs/fix.patch` | EXIT=128 (`No valid patches in input`) - nothing to reverse |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --worktree <worktree> > logs/extra-1.log 2>&1` | EXIT=0, `weakening, registration and ratchet checks pass against base 3436a808b6` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | EXIT=0, `RESULT: PASS` |

Gate table (`logs/gate-1.log`):

```
feature-check kads-new-p9-152 (base 3436a808b, 2 changed files; logs in .../build/feature-check)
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

Round 1's logs (same commands, with the skip-based test) are in the sibling folder
`new-p9-152.r1/logs`; nothing from them is claimed here.

## Test matrix (step 3)

| Path | Covered by |
| --- | --- |
| normal: a released note does not delay the next note | new slot, `dc.gig`, 44100 Hz / 256 frames, two rendered periods |
| failure: the skip itself | `logs/test-2-red.log` EXIT=1 with the historical advance reintroduced |
| exhaustion: note/voice pool full | unchanged code; `gigplayerSurvivesGlobalVoicePoolExhaustion`, `gigplayerPlaysMoreThan512OverlappingNotes`, `gigplayerKeepsEveryOverlappingNote` all pass in `test-4-family.log` |
| reconfiguration: another GIG file | the new slot drives `openFile` twice (the user's "choose another .gig" path); `gigplayerCallbackDoesNotWaitForAFileLoad` covers a concurrent load |
| audio thread | no product file changed; the test drives `playNote`/`play` on the test thread and allocates there, never inside a render |
| platform | the slot is built where the gigplayer module exists and a test host can load modules (`#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)`); `QDir` + `QT_TESTCASE_SOURCEDIR` paths, no POSIX-only absolute-path check, no Qt-6-only API |

## Self-check

- The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  This job made no product change (verdict ALREADY-FIXED), so the reverse of `logs/fix.patch` is
  empty: `git apply -R logs/fix.patch` exited 128 `No valid patches in input` and the file is 0
  bytes. Instead the historical defect was reintroduced on purpose
  (`logs/reintroduce-skip.patch`, product file only): build `EXIT=0`, test `EXIT=1`, failure
  message `the release period rendered 0, the next period rendered 111.60879`; after
  `git apply -R` (EXIT=0) and a rebuild (EXIT=0) the same test exits 0.
- The test is deterministic: no wall-clock timing, sleeps, timers or threads. It drives
  `NotePlayHandleManager::acquire`, `Instrument::playNote`, `Instrument::play` and the
  `openFile` slot directly, and the only input is the constant-level `dc.gig` fixture; the
  engine's 44100 Hz / 256 frames come from the existing `initTestCase`.
- The fix is at the cause and complete: nothing product-side was changed; every release site of
  the note walk uses the captured `nextSlot` (`plugins/GigPlayer/GigPlayer.cpp:956`,
  `:967-971`, `:1069-1074`), `clearNotes` (`:896-902`) re-reads the head, and the voice walk
  (`:1045-1062`) captures `nextVoice` before releasing. The only other caller of `releaseNote`
  is `clearNotes`, which cannot skip.
- No collateral damage: the diff against base `3436a808b6` is `tests/src/plugins/PluginPortsMigrationTest.cpp`
  (one declaration, one slot) plus this report - no product file, save format, command, undo step
  or limit changed, so old projects load exactly as before. Nor is any existing test weakened:
  no assertion is removed (the check's assertion counter is balanced by the new `QVERIFY2`s) and
  no skip is added (`kads_submit_extra.py` EXIT=0). The plugin family run is 96 passed / 4 failed
  / 2 skipped, the same four failures and two skips as round 1 and as the accepted
  `docs/qwen-fixes-2026-10/cluster-new-p9-151.md`.
- ALREADY-FIXED evidence: `plugins/GigPlayer/GigPlayer.cpp:953-975` (captured `nextSlot`, both
  release sites, `slotIndex = nextSlot`), `:688-707` (`releaseNote` unlinks), `:775-794`
  (`removeFromNoteOrder` patches neighbours), and commit `ffe21f4714` reachable from HEAD
  (`git merge-base --is-ancestor` EXIT=0).

## Pre-submit check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-152`
is run at the end of this round; its table and exit code are in `logs/submit-1.log`, and the
result is repeated in the closing message. The five ASK items are answered under Self-check
above. The proof manifest is `logs/proof.json`: three `code-reference` artifacts
(`plugins/GigPlayer/GigPlayer.cpp:956`, `:1074`, `:701`) and the `regression-test` artifact for
`PluginPortsMigrationTest::gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod`
(`red_exit` 1, `green_exit` 0, with the commands that apply and revert
`logs/reintroduce-skip.patch`).

## Other findings

- `PluginPortsMigrationTest` has four failures in this build tree that have nothing to do with
  GigPlayer, and they reproduce with the new slot excluded from the process (round 1's
  `test-5-unrelated.log`, EXIT=4):
  `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange` and
  `slice8PluginsAreLiveAndExact` ("malletsstk rendered silence") need the STK rawwave data,
  which is not found here; `nonRealtimeLadspaEffectsAreInvalid` needs the SWH Decimator fixture,
  and `build/tests/ladspa-fixtures/` only holds `partial_init_failure.so`. The same four are
  recorded as pre-existing in `docs/qwen-fixes-2026-10/cluster-new-p9-151.md`. Not investigated
  or fixed here.
- `tests/reference/GigPlayer/GigPlayer.cpp:388-400` still contains the erase/increment loop.
  That is intended: it is the frozen pre-migration reference for the part-C comparison, not
  product code, and changing it would change the comparison baseline.
