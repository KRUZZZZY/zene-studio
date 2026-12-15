/*
 * MidiClipLinkedNoteToolsUndoTest.cpp - a note tool on a linked clip is ONE undo
 *                                        step over the whole link group
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

// WHAT THIS FILE PROVES. A note tool edits the note list of ONE clip
// (MidiClip::reverseNotes / splitNotes / splitNotesAlongLine, and its sibling
// MidiClip::clear), and MidiClip::notesChanged() then mirrors the new list onto
// every linked peer (ClipLinks::mirrorContent). docs/LINKED-CLIPS.md "the rules"
// 4 states the contract: "One edit is one undo step. Control commands, arranger
// edits and note gestures checkpoint the source and every member written as one
// step." Before the fix each tool checkpointed the EDITED CLIP only and the
// mirror pushed a second step for the peers, so one Ctrl+Z restored the peers
// alone and left the group with the edited clip ahead of them.
//
// Every scene is built through the control surface (the clips, the link group)
// and every result is read back through it (roll.get_state), so the test states
// what a session sees. The edits themselves are the engine entry points the
// piano roll calls; the undo is the engine's own ProjectJournal, the stack
// Ctrl+Z and control.undo both unwind.

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include "ClipLinkTestSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiClip.h"
#include "Note.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace cliplinktest;

namespace
{

//! A note tool's clip: a MIDI clip on a track of its own, built by the support
//! fixtures (clip.add through the surface).
QString noteToolClip() { return addMidiClip(QStringLiteral("linked note tool")); }

//! Puts \a peer into \a anchor's link group through the surface.
bool linkTo(const QString& anchor, const QString& peer)
{
	const ControlResult linked = ControlRegistry::instance()->invoke(QStringLiteral("clip.link_create"),
		QJsonObject{{QStringLiteral("clip"), anchor}, {QStringLiteral("clips"), QJsonArray{peer}}});
	return linked.ok;
}

//! The engine object of a clip id, the way every note tool's caller holds it.
MidiClip* objectOf(const QString& clipId)
{
	control::ClipRef ref;
	ControlResult error;
	return control::resolveMidiClip(clipId, &ref, &error);
}

/*! The clip's note list as "key@position:length;...", in the order the clip
 *  holds it. Read through roll.get_state, so the comparison is over what the
 *  surface reports for that clip - and a peer's list is its OWN list. */
QString noteListOf(const QString& clipId)
{
	QStringList parts;
	for (const QJsonValue& value : notesOf(clipId))
	{
		const QJsonObject note = value.toObject();
		parts.append(QStringLiteral("%1@%2:%3").arg(note.value(QStringLiteral("key")).toInt())
			.arg(note.value(QStringLiteral("position")).toInt())
			.arg(note.value(QStringLiteral("length")).toInt()));
	}
	return parts.join(QLatin1Char(';'));
}

int noteCountOf(const QString& clipId) { return noteCount(clipId); }

ProjectJournal* journal() { return Engine::projectJournal(); }

//! The piano roll's own note entry point: an add mirrors onto the peers.
void addNoteTo(MidiClip* clip, int length, int position, int key)
{
	clip->addNote(Note(TimePos(length), TimePos(position), key), false);
}

} // namespace

class MidiClipLinkedNoteToolsUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Every case starts from a fresh project and the declared undo bound: the
	//! exhaustion case lowers the cap, and a cap left low would make the next
	//! case's depth meaningless.
	void init()
	{
		Engine::getSong()->clearProject();
		QVERIFY(journal() != nullptr);
		QVERIFY(journal()->setMaxUndoStates(ProjectJournal::MAX_UNDO_STATES));
	}

	//! Reverse Notes on one member: one step, and that step takes BOTH members
	//! back. Before the fix the edited clip's capture and the mirror's capture
	//! were two steps (depth + 2).
	void reversingALinkedClipsNotesUndoesTheWholeGroupInOneStep()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 12, 0, 60);
		addNoteTo(clip, 24, 48, 64);
		const QString before = QStringLiteral("60@0:12;64@48:24");
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);  // linked first, so the mirror filled the peer
		const int depth = journal()->undoDepth();

		clip->reverseNotes(clip->notes());
		const QString reversed = QStringLiteral("64@0:24;60@60:12");
		QCOMPARE(noteListOf(a), reversed);
		QCOMPARE(noteListOf(b), reversed);
		QCOMPARE(journal()->undoDepth(), depth + 1);  // one edit, one step

		journal()->undo();
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);
		QCOMPARE(journal()->undoDepth(), depth);
	}

	//! Split notes on one member: one step over the group, and the peers get the
	//! two halves too (the mirror is what writes them).
	void splittingALinkedClipsNotesUndoesTheWholeGroupInOneStep()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 48, 0, 60);
		const QString before = QStringLiteral("60@0:48");
		QCOMPARE(noteListOf(b), before);
		const int depth = journal()->undoDepth();

		clip->splitNotes(clip->notes(), TimePos(24));
		const QString split = QStringLiteral("60@0:24;60@24:24");
		QCOMPARE(noteListOf(a), split);
		QCOMPARE(noteListOf(b), split);
		QCOMPARE(journal()->undoDepth(), depth + 1);

		journal()->undo();
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);
	}

	//! Split along a line on one member: the same one step over the group.
	void splittingALinkedClipsNotesAlongALineUndoesTheWholeGroupInOneStep()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 96, 0, 62);
		const QString before = QStringLiteral("62@0:96");
		QCOMPARE(noteListOf(b), before);
		const int depth = journal()->undoDepth();

		// A line from (tick 0, key 60) to (tick 96, key 64) crosses the note at 36.
		clip->splitNotesAlongLine(clip->notes(), TimePos(0), 60, TimePos(96), 64, false);
		const QString split = QStringLiteral("62@0:36;62@36:60");
		QCOMPARE(noteListOf(a), split);
		QCOMPARE(noteListOf(b), split);
		QCOMPARE(journal()->undoDepth(), depth + 1);

		journal()->undo();
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);
	}

	//! The sibling in the same file: MidiClip::clear() checkpoints the edited clip
	//! and then mirrors, so it had the same two-step shape.
	void clearingALinkedClipsNotesUndoesTheWholeGroupInOneStep()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 12, 0, 60);
		addNoteTo(clip, 24, 48, 64);
		const QString before = QStringLiteral("60@0:12;64@48:24");
		QCOMPARE(noteListOf(b), before);
		const int depth = journal()->undoDepth();

		clip->clear();
		QCOMPARE(noteCountOf(a), 0);
		QCOMPARE(noteCountOf(b), 0);
		QCOMPARE(journal()->undoDepth(), depth + 1);

		journal()->undo();
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);
	}

	//! An unlinked clip has no peers to capture: the edit must stay ONE step and
	//! must not record anything extra.
	void reversingAnUnlinkedClipsNotesIsStillOneStep()
	{
		const QString a = noteToolClip();
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 12, 0, 60);
		addNoteTo(clip, 24, 48, 64);
		const QString before = QStringLiteral("60@0:12;64@48:24");
		const int depth = journal()->undoDepth();

		clip->reverseNotes(clip->notes());
		QCOMPARE(noteListOf(a), QStringLiteral("64@0:24;60@60:12"));
		QCOMPARE(journal()->undoDepth(), depth + 1);
		journal()->undo();
		QCOMPARE(noteListOf(a), before);
	}

	//! Exhaustion: with the stack capped at two steps the group edit is STILL one
	//! step over both members. A merge named by an index would reach past this
	//! edit once the cap evicts under it; the serial the fix records cannot.
	void aCappedUndoStackStillFoldsTheGroupEditIntoOneStep()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 12, 0, 60);
		addNoteTo(clip, 24, 48, 64);
		const QString before = QStringLiteral("60@0:12;64@48:24");
		QCOMPARE(noteListOf(b), before);
		QVERIFY(journal()->setMaxUndoStates(2));

		clip->reverseNotes(clip->notes());
		QCOMPARE(noteListOf(b), noteListOf(a));  // both members moved
		journal()->undo();
		QCOMPARE(noteListOf(a), before);  // the edited clip
		QCOMPARE(noteListOf(b), before);  // and the peer, in the same step
	}

	void aSingleUndoSlotPreservesTheWholeGroup()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 12, 0, 60);
		addNoteTo(clip, 24, 48, 64);
		const QString before = noteListOf(a);
		QVERIFY(journal()->setMaxUndoStates(1));
		clip->reverseNotes(clip->notes());
		QCOMPARE(noteListOf(a), QStringLiteral("64@0:24;60@60:12"));
		journal()->undo();
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);
	}

	void aTwoSlotUndoStackPreservesKnifeEdit()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		addNoteTo(clip, 96, 0, 62);
		const QString before = noteListOf(a);
		QVERIFY(journal()->setMaxUndoStates(2));
		clip->splitNotesAlongLine(clip->notes(), TimePos(0), 60, TimePos(96), 64, false);
		QCOMPARE(noteListOf(a), QStringLiteral("62@0:36;62@36:60"));
		journal()->undo();
		QCOMPARE(noteListOf(a), before);
		QCOMPARE(noteListOf(b), before);
	}

	//! Failure paths take no step at all: an empty note list and a horizontal line
	//! both return before the checkpoint.
	void editingNothingRecordsNoStep()
	{
		const QString a = noteToolClip();
		const QString b = noteToolClip();
		QVERIFY(linkTo(a, b));
		MidiClip* clip = objectOf(a);
		QVERIFY(clip != nullptr);
		const int depth = journal()->undoDepth();

		clip->reverseNotes(clip->notes());
		QCOMPARE(journal()->undoDepth(), depth);
		clip->splitNotes(clip->notes(), TimePos(24));
		QCOMPARE(journal()->undoDepth(), depth);
		addNoteTo(clip, 96, 0, 62);
		const int afterAdd = journal()->undoDepth();
		clip->splitNotesAlongLine(clip->notes(), TimePos(0), 60, TimePos(96), 60, false);
		QCOMPARE(journal()->undoDepth(), afterAdd);  // key1 == key2: no split, no step
	}
};

QTEST_MAIN(MidiClipLinkedNoteToolsUndoTest)
#include "MidiClipLinkedNoteToolsUndoTest.moc"
