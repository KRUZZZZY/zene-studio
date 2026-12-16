/*
 * NoteSelectionIdentityTest.cpp - the control selection store keeps the SELECTED NOTES'
 *                               identities, so a removal cannot shift it onto another note.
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
 * License along with this program (if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

/*! The control selection store (control::selectNotes) used to keep the selected notes as
 *  POSITIONS in the clip's note list. A position names whichever note slides into it, so any
 *  removal that shortens the list moved the selection onto a note the client never selected:
 *  select the middle note of three, remove the first one, and the selection named the LAST
 *  note. note.remove remapped its own shift, but every other removal path (note.remove_many,
 *  note.slice, the clipboard verbs) did not, so the defect was reachable from the plain
 *  command surface.
 *
 *  The store keeps the selected notes' ids now (Note::id(), SPEC-stable-ids.md slice 2), which
 *  travel with the note objects: a removal leaves every surviving selected note selected, and
 *  the removed one is simply no longer in the clip.
 *
 *  The removal path through note.remove is covered by
 *  tests/src/core/ControlEditCommandsTest.cpp (aNoteRemovalDoesNotShiftTheSelectionOntoAnotherNote)
 *  and the re-sort through note.move by aNoteMoveDoesNotShiftTheSelectionOntoAnotherNote. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlRegistry.h"
#include "Engine.h"

using namespace lmms;

class NoteSelectionIdentityTest : public QObject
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

	/*! The same defect as aNoteRemovalDoesNotShiftTheSelectionOntoAnotherNote,
	 *  reached through a removal that does not hand-remap the store: note.remove
	 *  fixes its own shift (src/core/ControlCommandsNotes.cpp), but note.remove_many
	 *  just deletes the notes it was given, so the stored position still names
	 *  whichever note slid into it. Selecting the middle note of three and
	 *  removing the first leaves the selection naming the LAST note - a note the
	 *  client never selected.
	 */
	void removingAnEarlierNoteManyTimesKeepsTheSelectionOnTheSameNote()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlResult addedTrack = registry->invoke(QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(addedTrack.ok, qPrintable(addedTrack.errorMessage));
		const ControlResult addedClip = registry->invoke(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), addedTrack.result.value(QStringLiteral("track")).toString()},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}});
		QVERIFY2(addedClip.ok, qPrintable(addedClip.errorMessage));
		const QString clip = addedClip.result.value(QStringLiteral("clip")).toString();

		QStringList ids;
		for (int i = 0; i < 3; ++i)
		{
			const ControlResult added = registry->invoke(QStringLiteral("note.add"),
				QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("key"), 60 + i},
					{QStringLiteral("position"), i * 24}, {QStringLiteral("length"), 12}});
			QVERIFY2(added.ok, qPrintable(added.errorMessage));
			ids.append(added.result.value(QStringLiteral("note")).toString());
		}

		// Select the MIDDLE note.
		const ControlResult selected = registry->invoke(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("notes"), QJsonArray{ids.at(1)}}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QCOMPARE(selected.result.value(QStringLiteral("selected_notes")).toArray().first().toString(),
			ids.at(1));

		// Remove the FIRST note. The selected note keeps its id; only its position moves.
		QVERIFY2(registry->invoke(QStringLiteral("note.remove_many"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("notes"), QJsonArray{ids.at(0)}}}).ok,
			"the first note did not remove");

		const ControlResult rolled = registry->invoke(QStringLiteral("roll.get_state"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(rolled.ok, qPrintable(rolled.errorMessage));
		QCOMPARE(rolled.result.value(QStringLiteral("notes")).toArray().size(), 2);
		const QJsonArray selectedNotes = rolled.result.value(QStringLiteral("selected_notes")).toArray();
		QCOMPARE(selectedNotes.size(), 1);
		QVERIFY2(selectedNotes.first().toString() == ids.at(1),
			qPrintable(QStringLiteral("after removing the first note the selection reported "
				"note \"%1\", but the note that WAS selected is \"%2\" - the selection landed on "
				"a note the client never selected")
				.arg(selectedNotes.first().toString(), ids.at(1))));
	}

	/*! Luna cluster new-p14-34: note.paste and note.duplicate promise the notes they add
	 *  "become the selection" (ControlCommandsNoteClipboard.cpp addSelected()), and they do
	 *  set the notes' own selected flags - but they never wrote the selection store
	 *  (control::selectNotes) that roll.get_state reports and that the store-based
	 *  selection scopes read (control::scopeNotes). After a paste the flags said the
	 *  pasted note was selected while roll.get_state still named the note selected
	 *  before the paste, so a store-scoped command edited the old selection.
	 */
	void pasteAndDuplicateBecomeTheSelectionStoreSelection()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlResult addedTrack = registry->invoke(QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(addedTrack.ok, qPrintable(addedTrack.errorMessage));
		const ControlResult addedClip = registry->invoke(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), addedTrack.result.value(QStringLiteral("track")).toString()},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}});
		QVERIFY2(addedClip.ok, qPrintable(addedClip.errorMessage));
		const QString clip = addedClip.result.value(QStringLiteral("clip")).toString();

		QStringList ids;
		for (int i = 0; i < 3; ++i)
		{
			const ControlResult added = registry->invoke(QStringLiteral("note.add"),
				QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("key"), 60 + i},
					{QStringLiteral("position"), i * 24}, {QStringLiteral("length"), 12}});
			QVERIFY2(added.ok, qPrintable(added.errorMessage));
			ids.append(added.result.value(QStringLiteral("note")).toString());
		}

		// Copy the middle note, then select the first one: the store holds the first note.
		QVERIFY2(registry->invoke(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("notes"), QJsonArray{ids.at(1)}}}).ok,
			"could not select the middle note");
		QVERIFY2(registry->invoke(QStringLiteral("note.copy"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("scope"), QStringLiteral("selection")}}).ok,
			"could not copy the middle note");
		QVERIFY2(registry->invoke(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("notes"), QJsonArray{ids.at(0)}}}).ok,
			"could not select the first note");

		// Paste: the pasted note becomes the selection - in the store roll.get_state
		// reports, not only in the note flags.
		const ControlResult pasted = registry->invoke(QStringLiteral("note.paste"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("position"), 96}});
		QVERIFY2(pasted.ok, qPrintable(pasted.errorMessage));
		const QString pastedId = pasted.result.value(QStringLiteral("notes")).toArray().first().toString();
		const ControlResult rolled = registry->invoke(QStringLiteral("roll.get_state"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(rolled.ok, qPrintable(rolled.errorMessage));
		const QJsonArray selectedAfterPaste = rolled.result.value(QStringLiteral("selected_notes")).toArray();
		QCOMPARE(selectedAfterPaste.size(), 1);
		QVERIFY2(selectedAfterPaste.first().toString() == pastedId,
			qPrintable(QStringLiteral("after note.paste roll.get_state reported selected note \"%1\", "
				"but the pasted note \"%2\" was promised as the selection")
				.arg(selectedAfterPaste.first().toString(), pastedId)));

		// Duplicate the (pasted) selection: the copies become the selection the same way.
		const ControlResult duplicated = registry->invoke(QStringLiteral("note.duplicate"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("scope"), QStringLiteral("selection")}});
		QVERIFY2(duplicated.ok, qPrintable(duplicated.errorMessage));
		const QString duplicatedId = duplicated.result.value(QStringLiteral("notes")).toArray().first().toString();
		const ControlResult rolledAgain = registry->invoke(QStringLiteral("roll.get_state"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(rolledAgain.ok, qPrintable(rolledAgain.errorMessage));
		const QJsonArray selectedAfterDuplicate =
			rolledAgain.result.value(QStringLiteral("selected_notes")).toArray();
		QCOMPARE(selectedAfterDuplicate.size(), 1);
		QVERIFY2(selectedAfterDuplicate.first().toString() == duplicatedId,
			qPrintable(QStringLiteral("after note.duplicate roll.get_state reported selected note \"%1\", "
				"but the duplicated note \"%2\" was promised as the selection")
				.arg(selectedAfterDuplicate.first().toString(), duplicatedId)));
	}

	//! Luna cluster new-p15-14: the deterministic position roll reverses the two
	//! notes' list order, but roll.get_state must keep reporting the selected note id.
	void randomizeReorderingNotesKeepsTheSelectionOnItsIdentity()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlResult addedTrack = registry->invoke(QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(addedTrack.ok, qPrintable(addedTrack.errorMessage));
		const ControlResult addedClip = registry->invoke(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), addedTrack.result.value(QStringLiteral("track")).toString()},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}});
		QVERIFY2(addedClip.ok, qPrintable(addedClip.errorMessage));
		const QString clip = addedClip.result.value(QStringLiteral("clip")).toString();

		const ControlResult first = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 24}, {QStringLiteral("length"), 24}});
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		const ControlResult second = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("key"), 62},
				{QStringLiteral("position"), 48}, {QStringLiteral("length"), 24}});
		QVERIFY2(second.ok, qPrintable(second.errorMessage));
		const QString firstId = first.result.value(QStringLiteral("note")).toString();
		const QString secondId = second.result.value(QStringLiteral("note")).toString();
		QVERIFY2(registry->invoke(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("notes"), QJsonArray{firstId}}}).ok,
			"could not select the first note");

		const ControlResult rolled = registry->invoke(QStringLiteral("note.randomize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("velocity_jitter"), 0.0},
				{QStringLiteral("position_jitter"), 48}, {QStringLiteral("seed"), 2}});
		QVERIFY2(rolled.ok, qPrintable(rolled.errorMessage));
		const ControlResult state = registry->invoke(QStringLiteral("roll.get_state"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		const QJsonArray notes = state.result.value(QStringLiteral("notes")).toArray();
		QCOMPARE(notes.size(), 2);
		QCOMPARE(notes.at(0).toObject().value(QStringLiteral("id")).toString(), secondId);
		QCOMPARE(notes.at(1).toObject().value(QStringLiteral("id")).toString(), firstId);
		QVERIFY(!notes.at(0).toObject().value(QStringLiteral("selected")).toBool());
		QVERIFY(notes.at(1).toObject().value(QStringLiteral("selected")).toBool());
		const QJsonArray selected = state.result.value(QStringLiteral("selected_notes")).toArray();
		QCOMPARE(selected.size(), 1);
		QCOMPARE(selected.first().toString(), firstId);
	}

	/*! Cluster new-p21-45: note.select takes a LIST of note ids and the same id may appear in
	 *  it more than once. The store keeps the notes' own ids and collapses them
	 *  (src/core/ControlEditSupport.cpp:270-284), and the reply walks selectedNoteIndices
	 *  (src/core/ControlCommandsNoteSelect.cpp:133-140), which names each note once - so a
	 *  repeated id reaches neither the store nor the reply twice. Pinned here because the
	 *  claimed symptom (a selection holding duplicates) is exactly what a reply built from the
	 *  raw requested positions, or a store that kept positions unsorted, would produce.
	 */
	void selectingTheSameNoteTwiceReportsItOnce()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlResult addedTrack = registry->invoke(QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(addedTrack.ok, qPrintable(addedTrack.errorMessage));
		const ControlResult addedClip = registry->invoke(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), addedTrack.result.value(QStringLiteral("track")).toString()},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}});
		QVERIFY2(addedClip.ok, qPrintable(addedClip.errorMessage));
		const QString clip = addedClip.result.value(QStringLiteral("clip")).toString();

		QStringList ids;
		for (int i = 0; i < 3; ++i)
		{
			const ControlResult added = registry->invoke(QStringLiteral("note.add"),
				QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("key"), 60 + i},
					{QStringLiteral("position"), i * 24}, {QStringLiteral("length"), 12}});
			QVERIFY2(added.ok, qPrintable(added.errorMessage));
			ids.append(added.result.value(QStringLiteral("note")).toString());
		}

		// The same two ids twice each; the third note is left out.
		const ControlResult selected = registry->invoke(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip},
				{QStringLiteral("notes"), QJsonArray{ids.at(0), ids.at(0), ids.at(1), ids.at(1)}}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		const QJsonArray reported = selected.result.value(QStringLiteral("selected_notes")).toArray();
		QCOMPARE(reported.size(), 2);
		QVERIFY(reported.contains(QJsonValue(ids.at(0))));
		QVERIFY(reported.contains(QJsonValue(ids.at(1))));
		QCOMPARE(selected.result.value(QStringLiteral("previous_notes")).toArray().size(), 0);

		// The store roll.get_state reads, and the notes' own flags, agree: two notes, once each.
		const ControlResult state = registry->invoke(QStringLiteral("roll.get_state"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		const QJsonArray stored = state.result.value(QStringLiteral("selected_notes")).toArray();
		QCOMPARE(stored.size(), 2);
		QVERIFY(stored.contains(QJsonValue(ids.at(0))));
		QVERIFY(stored.contains(QJsonValue(ids.at(1))));
		QVERIFY(!stored.contains(QJsonValue(ids.at(2))));
		const QJsonArray notes = state.result.value(QStringLiteral("notes")).toArray();
		QCOMPARE(notes.size(), 3);
		QVERIFY(notes.at(0).toObject().value(QStringLiteral("selected")).toBool());
		QVERIFY(notes.at(1).toObject().value(QStringLiteral("selected")).toBool());
		QVERIFY(!notes.at(2).toObject().value(QStringLiteral("selected")).toBool());
	}
};

QTEST_MAIN(NoteSelectionIdentityTest)
#include "NoteSelectionIdentityTest.moc"
