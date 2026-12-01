FALSE-POSITIVE

# Cluster new-p15-76 - "Copying inline automation can add an extra clip to its track"

Verdict: **FALSE-POSITIVE**. The reported mechanism is real code, but its precondition - "when the
source automation clip is attached to a track" - is never true for inline automation, so no user
action can leave an extra clip on a track.

The finding points at `include/InlineAutomation.h:45`:

- `InlineAutomation`'s copy constructor clones the inline clip
  (`include/InlineAutomation.h:45`) and re-binds it to the copy
  (`include/InlineAutomation.h:47-51`).
- `AutomationClip::clone()` builds the clone through the copy constructor
  (`include/AutomationClip.h:401-404`), whose base initialiser is `Clip(_clip_to_copy)`
  (`src/core/AutomationClip.cpp:142`).
- `Clip`'s copy constructor adds the copy to the copied clip's track when that track is non-null:
  `if (getTrack()) { getTrack()->addClip(this); }` (`src/core/Clip.cpp:129-132`).

So a clone of a *track-attached* clip would be registered on that track. An inline automation clip
is never track-attached, which is why the symptom cannot occur.

## Why the premise cannot hold (code, this session)

- The inline clip is created in exactly ONE place, with a null track:
  `include/InlineAutomation.h:89` - `m_autoClip = std::make_unique<AutomationClip>(nullptr);`.
  A whole-tree search for `make_unique<AutomationClip>` / `AutomationClip(nullptr)` finds no other
  null-track construction in product code; the other two construction sites are a real track's clip
  factory (`src/tracks/AutomationTrack.cpp:61`) and `AutomationClip::globalAutomationClip()`
  (`src/core/AutomationClip.cpp:1475`), and both pass a track that the clip belongs to.
- `Clip::m_track` is private with no setter (`include/Clip.h:387`). It is assigned only in the two
  constructors: from the track argument (`src/core/Clip.cpp:58`) and from the copied clip
  (`src/core/Clip.cpp:107`). For an inline clip both values are null.
- `Track::addClip()` (which does `m_clips.push_back(clip)`, `src/core/Track.cpp:1096-1109`) is
  called only from those two constructors: `src/core/Clip.cpp:72-75` and `src/core/Clip.cpp:129-132`.
  No other product site registers a clip on a track.
- The intended contract is written down in the code: `include/ProjectJournal.h:409-413` -
  "the journal knows every clip of the session, including the inline automation clip of a note,
  which is on no track at all".
- Both user copy paths reach the same copy constructor and both keep the clip track-less: copying a
  note (`src/core/Note.cpp:321-329`, `std::make_shared<DetuningHelper>(*newNote->m_detuning)` at
  `:326`, forwarded by `include/DetuningHelper.h:42-45`) and duplicating a MIDI clip
  (`src/tracks/MidiClip.cpp:60-73`, `note->clone()` at `:69`).

The clone is therefore owned by exactly one owner - the destination helper's
`std::unique_ptr<AutomationClip>` - and `getTrack()` is null for it, so the `addClip()` in
`Clip::Clip(const Clip&)` is not taken. A detach or a "clone without registering" would be dead
code for a state no product path produces, so no product change was made.

## Evidence I ran: a probe on unchanged product code

A temporary test slot was inserted into the existing test file for the area
(`tests/src/tracks/AutomationTrackTest.cpp`, next to `testCopyUnautomatedInlineAutomation`), built,
and run against the unchanged product code; the file was then restored (clean tree). It should PASS
on unchanged code if the finding's premise cannot occur, and it did:

```cpp
	// TEMPORARY PROBE (cluster new-p15-76), removed after the run
	void testProbeCopyInlineAutomationTrackClipCount()
	{
		using namespace lmms;

		auto song = Engine::getSong();
		InstrumentTrack instrumentTrack(song);
		MidiClip midiClip(&instrumentTrack);
		midiClip.changeLength(TimePos(4, 0));
		Note* note = midiClip.addNote(Note(TimePos(4, 0)), false);
		note->createDetuning();
		AutomationClip* clip = note->detuning()->automationClip();
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		clip->putValue(TimePos(0, 0), 0.0);
		clip->putValue(TimePos(4, 0), 1.0);
		QVERIFY(clip->hasAutomation());
		QVERIFY(clip->getTrack() == nullptr);

		const int clipsBefore = instrumentTrack.numOfClips();
		std::unique_ptr<Note> copy(note->clone());
		QVERIFY(copy != nullptr);
		QVERIFY(copy->detuning() != nullptr);
		QCOMPARE(instrumentTrack.numOfClips(), clipsBefore);
		QVERIFY(copy->detuning()->automationClip() != clip);
		QVERIFY(copy->detuning()->automationClip()->getTrack() == nullptr);
		QCOMPARE(copy->detuning()->automationClip()->getTimeMap().size(),
			clip->getTimeMap().size());
	}
```

The slot has no skip, no sleep and no wall clock: it copies a note with a populated inline curve
through `Note::clone()` and compares integer clip counts and pointers.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-76.r1/logs` (`L` below).

| Check | Exact command | Exit |
|---|---|---:|
| Build with the probe (worktree root) | `cmake --build build --target AutomationTrackTest -j4 > L/build-1-probe.log 2>&1; echo EXIT=$? >> L/build-1-probe.log` | 0 |
| Probe test family (`build/tests`) | `ctest -R '^AutomationTrackTest$' --output-on-failure > L/test-1-probe.log 2>&1; echo EXIT=$? >> L/test-1-probe.log` | 0 |
| Probe slot alone (`build/tests`) | `./AutomationTrackTest testProbeCopyInlineAutomationTrackClipCount > L/test-2-probe-direct.log 2>&1; echo EXIT=$? >> L/test-2-probe-direct.log` | 0 |
| Restore the test file (worktree root) | `cp $TMPDIR/p15-76-probe/AutomationTrackTest.cpp.orig tests/src/tracks/AutomationTrackTest.cpp; git status --short` (empty output) | 0 |
| Rebuild after restore (worktree root) | `cmake --build build --target AutomationTrackTest -j4 > L/build-2-restore.log 2>&1; echo EXIT=$? >> L/build-2-restore.log` | 0 |
| Gates, clean tree (worktree root) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-1.log 2>&1; echo EXIT=$? >> L/gates-1.log` | 0 |
| Commit the report (worktree root) | `git add docs/qwen-fixes-2026-10/cluster-new-p15-76.md && git commit -m "docs(cluster-new-p15-76): ..." > L/commit-1.log 2>&1; echo EXIT=$? >> L/commit-1.log` | 0 |
| Gates, committed tree (worktree root) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-2-final.log 2>&1; echo EXIT=$? >> L/gates-2-final.log` | 0 |
| Pre-submit check (worktree root) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-76 > L/submit-1.log 2>&1; echo EXIT=$? >> L/submit-1.log` | 0 |

`submit-1.log` was produced at commit `6b73dbe332` (the report commit); the only later change is
this table's addendum, which touches no product or test file.

The probe run reported `PASS : AutomationTrackTest::testProbeCopyInlineAutomationTrackClipCount()`
and `Totals: 3 passed, 0 failed` (`test-2-probe-direct.log`); the family run reported
`1/1 Test #677: AutomationTrackTest ... Passed` (`test-1-probe.log`); the gates table reported
`RESULT: PASS` on all eight rows (`gates-1.log`).

There is no `fix.patch` reverse/apply round (brief step 4b) because there is no product hunk to
revert: this verdict claims no product change, and `git status` is clean apart from this report.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   There is no product change, so nothing to revert: this is a FALSE-POSITIVE verdict, and the
   comparable evidence is the reverse - a probe on the *unchanged* product code passes
   (`test-2-probe-direct.log`, EXIT=0, 3 passed), which is what shows the reported symptom does not
   occur. The submitted diff contains no product or test file, so no test can pass without a fix.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The probe copies a note
   through `Note::clone()` and compares integer clip counts and object pointers; no timer, sleep,
   thread or engine render is involved. Nothing had to be injected.
3. **"The fix is at the cause and complete: every caller and sibling was checked."** No fix. Every
   construction site of `AutomationClip` and every caller of `Track::addClip` was checked (see the
   list above); `AutomationClip::clone()` is also used by `clip.duplicate`
   (`src/core/ControlCommandsClip.cpp:480`), `clip.split` (`src/core/ArrangementEdits.cpp:75`,
   `src/core/SampleFrameEdits.cpp:208`), the arrange copy (`src/core/ControlCommandsClipArrange.cpp:80`)
   and track cloning (`src/core/ControlCommandsNoteMoves.cpp:100`) - all of those clone clips that
   legitimately belong to a track, where the registration is the intended behaviour.
4. **"No collateral damage: old projects load as before; any limit does not hit other callers."**
   No product code, test or data changed. The loaded inline clip keeps exactly the path it had:
   `AutomationClip::loadSettings()` fills the clip `InlineAutomation::automationClip()` created with
   a null track (`src/core/InlineAutomation.cpp:50-63`), and `InlineAutomation::saveSettings()`
   writes it back through the same clip.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** Given above: `include/InlineAutomation.h:89` (the only inline clip
   creation, null track), `include/Clip.h:387` plus `src/core/Clip.cpp:58` and `:107` (the only
   assignments of the clip's track), `src/core/Clip.cpp:72-75` and `:129-132` (the only
   `Track::addClip` callers), and the stated contract at `include/ProjectJournal.h:409-413`.

## Other findings

- Latent hazard, not fixed here: if some future path ever attached an inline automation clip to a
  track, `Clip::Clip(const Clip&)` (`src/core/Clip.cpp:129-132`) would register the copy while
  `InlineAutomation` keeps it in a `std::unique_ptr` (`include/InlineAutomation.h:45`), i.e. the
  track would hold a pointer that dies with the helper. Today no product path produces that state,
  so a detach would be an unguarded change with no honest failing test; it is recorded for whoever
  adds such a path.
