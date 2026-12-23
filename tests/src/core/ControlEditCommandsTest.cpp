/*
 * ControlEditCommandsTest.cpp - unit tests for the notes / clips / tracks command
 *                               group (SPEC-zene-studio.md A11-A16).
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QScopeGuard>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlResultCheck.h"
#include "ControlEdit.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"
#include "Song.h"
#include "Note.h"

using namespace lmms;

//! The song's track order, by stable id. The arrangement's ORDER is not a
//! serialized property of any track, so it is read off the container itself.
static QStringList trackOrder()
{
	QStringList ids;
	for (const Track* track : Engine::getSong()->tracks()) { ids << control::trackIdOf(track); }
	return ids;
}

//! The track's own mute flag, as track.get_state reports it.
static bool muted(const QString& track)
{
	const ControlResult state = ControlRegistry::instance()->invoke(QStringLiteral("track.get_state"),
		QJsonObject{{QStringLiteral("track"), track}});
	return state.ok && state.result.value(QStringLiteral("muted")).toBool();
}

//! The track's own solo flag, as track.get_state reports it.
static bool soloed(const QString& track)
{
	const ControlResult state = ControlRegistry::instance()->invoke(QStringLiteral("track.get_state"),
		QJsonObject{{QStringLiteral("track"), track}});
	return state.ok && state.result.value(QStringLiteral("soloed")).toBool();
}

//! The journal's undo depth, as control.undo_depth reports it; -1 when the
//! command itself failed, which every caller's assertion reports as such.
static int undoDepth()
{
	const ControlResult depth = ControlRegistry::instance()->invoke(QStringLiteral("control.undo_depth"));
	return depth.ok ? depth.result.value(QStringLiteral("depth")).toInt() : -1;
}

//! How many transaction records the registry holds, as control.transactions
//! reports them; -1 when the command itself failed.
static int transactionRecords()
{
	const ControlResult all = ControlRegistry::instance()->invoke(QStringLiteral("control.transactions"));
	return all.ok ? all.result.value(QStringLiteral("transactions")).toArray().size() : -1;
}

//! The solo value of track.set_solo's NEWEST recorded inverse: the state the
//! last recorded track.set_solo call found.
static bool recordedSoloInverse()
{
	return revtest::stateOf(QStringLiteral("track.set_solo"))
		.value(QStringLiteral("inverse")).toObject()
		.value(QStringLiteral("args")).toObject()
		.value(QStringLiteral("solo")).toBool();
}

class ControlEditCommandsTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase();

	void cleanupTestCase();

	//! Every command of the group is registered with the contract's parts: a
	//! group.verb id, both schemas and a requires declaration (empty = headless).
	void requiredCommandsAreRegistered();

	//! Out-of-range note values are rejected by the schema, before any handler.
	void outOfRangeNoteValuesAreInvalidArgs();

	//! note.move's schema bounds the new START (0..MaxSongLength), but the note's
	//! END must fit inside the song too: a positive-length note moved to MaxSongLength
	//! would end past the limit. The move is refused, typed, with nothing changed.
	void noteMovePastSongLimitIsRefused();

	//! The end guard must survive lengths the schema never sees: Note::loadSettings
	//! reads a note's length straight from XML without a MaxSongLength clamp, so a
	//! loaded/model note can carry a positive length near INT_MAX. Adding that to a
	//! MaxSongLength start in 32-bit wraps negative and slips past an int32 check;
	//! the handler compares in a wide type, so the move is refused and the note is
	//! untouched.
	void noteMoveWithHugeLoadedLengthIsRefused();

	void selectionSaveRejectsNonStringClipIds();

	//! A malformed id and an absent id are different, typed failures.
	void malformedAndAbsentIdsAreTyped();

	//! The whole editing flow, in process: add a track, a clip, notes, edit one,
	//! read it back, delete it and undo. The engine paths are the real ones.
	void editingFlowAddsEditsAndUndoes();

	/*! BEFORE the fix, the selection was stored as POSITIONS in the note list
	 *  (control::selectNotes, src/core/ControlEditSupport.cpp) and roll.get_state
	 *  reported the ids of the notes AT those positions. Removing a note BEFORE a
	 *  selected one shifted every later note down one, so the stored position named
	 *  a different note: after removing note A, `selected_notes` named B before the
	 *  remove and named C after. The store keeps the selected notes' ids now.
	 */
	void aNoteRemovalDoesNotShiftTheSelectionOntoAnotherNote();

	/*! The same defect as the removal case above, reached the other way.
	 *  BEFORE the fix, note.move re-sorted the clip (clip->rearrangeAllNotes())
	 *  without remapping the stored positions, so a selected index silently
	 *  started naming a DIFFERENT note: selecting the first note and moving it
	 *  past the second left the selection pointing at position 0, which was
	 *  then the second note.
	 */
	void aNoteMoveDoesNotShiftTheSelectionOntoAnotherNote();

	//! track.set_arm is a REAL arm verb now (0.3.0, feature row 14): it starts a
	//! capture on the record route the track's position maps to, writes the take
	//! and journals it. This replaces the old "honest typed refusal" assertion
	//! that used to sit here - the refusal was correct about the tree it
	//! described and was itself the defect the feature list recorded.
	void trackSetArmStartsARealCapture();
	//! track.set_mute is a plain model write; track.set_solo is the product's whole
	//! solo action, so it unmutes the soloed track (Track::toggleSolo). Asserting
	//! both keeps the semantics of the two commands pinned.
	void trackMuteAndSoloReadBack();

	//! In a headless process the surface can name one clip, but the arranger selection did not come back.
	void headlessSelectionApplyReportsClipsSkipped();

	//! track.add's undo finds its track by id when it runs: track.remove and its undo rebuild the
	//! track as a new object, and the step used to remove the freed one it kept a pointer to.
	void trackAddUndoFindsItsTrackAfterARemovalIsUndone();

	//! Headless, track.set_solo has to drive Track::toggleSolo() itself (a display-ful
	//! instance gets it from TrackView's dataChanged hook). A request that changes
	//! nothing must not run it again: the second solo re-captured the ALREADY SOLOED
	//! mute states as the "before solo" snapshot, so the unsolo that follows restored
	//! them instead of the pre-solo ones.
	void trackSetSoloRepeatedInHeadlessModeIsIdempotent();

	//! track.set_arm_many answers 'tracks' = the ones it CHANGED. Disarming is
	//! not a refusal when the route is already disarmed, so the batch has to
	//! recognise that state itself - and a repeated id names one track, so it can
	//! be reported once at most.
	void trackSetArmManyReportsOnlyTheTracksItChanged();

	//! Batch arming rejects a non-string ID before changing any record route.
	void trackSetArmManyRejectsNonStringIdsBeforeArming();

	//! An idempotent track.set_solo must record nothing: no undo step (see below)
	//! and no transaction, because control.undo reads the NEWEST record and refuses
	//! to step past one it cannot reverse. The newest record after a no-op is
	//! therefore still the change before it, naming the state THAT change found -
	//! not !value, which would unsolo the track the no-op request asked to keep
	//! soloed. (This was trackSetSoloNoOpRequestInvertsToTheStateItFound: the same
	//! property, before the no-op stopped recording a step of its own.)
	void trackSetSoloNoOpRequestKeepsTheChangeBeforeIt();

	//! An idempotent track.set_solo must not add an undo step either: the composite
	//! checkpoint used to be recorded before the handler knew whether the flag moved,
	//! so a request for the value the track already had left a step that restores the
	//! state it found, and the Ctrl+Z after it spent itself on that step.
	void trackSetSoloNoOpRequestLeavesNoUndoStep();

	//! The exhaustion path: under a one-step cap that empty step did not merely sit
	//! on top of the stack, it EVICTED the solo's own step, so the edit could not be
	//! taken back at all. The no-op now pushes nothing, so the real solo stays.
	void trackSetSoloNoOpUnderAOneStepCapKeepsTheRealSolo();

	//! A folder track is a container with no clips of its own: Track::createClip()
	//! returns null for it. clip.add used to dereference that null (a crash). It must
	//! refuse the add instead, and the refusal must leave no undo step behind - the
	//! checkpoint is taken only for a track that can hold a clip.
	void clipAddOnAFolderTrackIsRefusedWithoutAnUndoStep();

	//! clip.delete's dry-run reply carries the whole clip state, so it carries
	//! note_count too - null for an audio clip, which has no note list
	//! (control::clipState). Its result schema declared that field as a bare
	//! number, so the reply broke the very contract the command advertised, and
	//! a checked dispatch turned the success into a Refused. clip.add declares the
	//! same field nullable; clip.delete has to say the same.
	void clipDeleteDeclaresItsNoteCountNullable();

	/*! cluster new-p14-67: the removal inverse re-creates the track at the INDEX
	 *  it was removed from. The capture/restore primitive appends
	 *  (control::restoreTrackFromXml -> Track::create -> the container's addTrack),
	 *  so an inverse that only recreated the track would put it AFTER the tracks
	 *  that followed it: removing B from A, B, C and undoing would leave A, C, B,
	 *  and the arrangement's order would change under a remove/undo cycle.
	 */
	void theRemovedTrackComesBackAtItsIndex();
};

#include "ControlEditCommandsTestParts1.h"
#include "ControlEditCommandsTestParts2.h"

QTEST_GUILESS_MAIN(ControlEditCommandsTest)
#include "ControlEditCommandsTest.moc"
