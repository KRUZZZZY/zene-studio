/*
 * NegativeNoteIdTest.cpp - cluster new-p23-182: a note element carrying a
 *                          negative (or unparseable) stored id keeps the
 *                          constructor id on the document-load path, and
 *                          that kept id is counted as a load assignment.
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

// The patrol finding (new-p23-182) read Note::setId in isolation: it returns
// early on a negative id without observing it or counting a load assignment,
// so "the project counter may later hand out a colliding number". The
// document-load caller does not rely on setId for that counting:
//
//   src/core/Note.cpp:706-719 - gated on ProjectIds::isDocumentElement(_this),
//   a parseable non-negative stored id goes through setId(), and every other
//   shape (negative, unparseable, absent) keeps the constructor id and calls
//   ProjectIds::noteLoadAssignment(id()), which raises the document floor
//   above the kept id (src/core/ProjectIds.cpp:242-249), so
//   restoreFromDocument (src/core/ProjectIds.cpp:185) can never hand it out
//   again. The kept id is m_id(ProjectIds::allocate()) from the constructor
//   (src/core/Note.cpp:188).
//
// This test pins that contract end to end on the real load path: a project
// whose two notes both claim id="-1" (and a second file with unparseable
// ids) must load with two distinct non-negative ids, at least one counted
// load assignment, the counter sitting above every kept id, and a
// save/reopen round trip that keeps the ids with zero load assignments.
// Removing the else branch at Note.cpp:713 makes the assignment count and
// the counter assertions fail deterministically (see proof.json red run).

#include <QtTest>

#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QVector>

#include "Engine.h"
#include "MidiClip.h"
#include "Note.h"
#include "ProjectIds.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

using namespace lmms;

namespace
{

/*! A project whose one midi clip holds two notes that both claim the stored
 *  id \a noteId. The track and the clip carry their own honest ids (90 and
 *  91) so they count nothing; `next-id` is omitted on purpose: the only
 *  thing that can reserve a kept constructor id is the load walk itself,
 *  never the file's own counter. */
QString projectWithStoredNoteIds(const QString& noteId)
{
	const QString note = QStringLiteral(" key=\"60\" vol=\"100\" pan=\"0\" len=\"384\" pos=\"%1\" type=\"0\" id=\"%2\"");
	return QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"1.2\" type=\"song\" creator=\"LMMS\" creatorversion=\"1.2.0\">\n"
		"  <head/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track type=\"0\" name=\"A\" muted=\"0\" id=\"90\">\n"
		"        <instrumenttrack/>\n"
		"          <midiclip steps=\"16\" name=\"c\" muted=\"0\" pos=\"0\" len=\"192\" type=\"0\" id=\"91\">\n"
		"            <note%1/>\n"
		"            <note%2/>\n"
		"          </midiclip>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"  </song>\n"
		"</lmms-project>\n")
		.arg(note.arg(QStringLiteral("0"), noteId), note.arg(QStringLiteral("48"), noteId));
}

/*! A project whose one midi clip holds ONE note claiming the stored id
 *  \a noteId. Track and clip carry honest ids (90 and 91) so they count
 *  nothing, and the duplicate-repair pass is a no-op for a lone note, so
 *  the loadSettings else branch (Note.cpp:713) is the only thing that can
 *  count (and reserve) its kept constructor id - which is what separates
 *  "counted at load" from "rescued by the repair pass". */
QString projectWithStoredSingleNoteId(const QString& noteId)
{
	return QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"1.2\" type=\"song\" creator=\"LMMS\" creatorversion=\"1.2.0\">\n"
		"  <head/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track type=\"0\" name=\"A\" muted=\"0\" id=\"90\">\n"
		"        <instrumenttrack/>\n"
		"          <midiclip steps=\"16\" name=\"c\" muted=\"0\" pos=\"0\" len=\"192\" type=\"0\" id=\"91\">\n"
		"            <note key=\"60\" vol=\"100\" pan=\"0\" len=\"384\" pos=\"0\" type=\"0\" id=\"%1\"/>\n"
		"          </midiclip>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"  </song>\n"
		"</lmms-project>\n")
		.arg(noteId);
}

/*! A project whose one midi clip holds ONE note with NO `id` attribute at
 *  all - the control case. Track and clip carry honest ids (90 and 91), so
 *  the note's line-717 branch is the only counter. It must count and
 *  reserve exactly like the invalid-id cases. */
QString projectWithSingleNoteNoId()
{
	return QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"1.2\" type=\"song\" creator=\"LMMS\" creatorversion=\"1.2.0\">\n"
		"  <head/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track type=\"0\" name=\"A\" muted=\"0\" id=\"90\">\n"
		"        <instrumenttrack/>\n"
		"          <midiclip steps=\"16\" name=\"c\" muted=\"0\" pos=\"0\" len=\"192\" type=\"0\" id=\"91\">\n"
		"            <note key=\"60\" vol=\"100\" pan=\"0\" len=\"384\" pos=\"0\" type=\"0\"/>\n"
		"          </midiclip>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"  </song>\n"
		"</lmms-project>\n");
}

} // namespace


class NegativeNoteIdTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;

	//! Writes \a xml to a fresh temp file and returns its path (empty on failure).
	QString writeTemp(const QString& name, const QString& xml)
	{
		const QString path = m_dir.filePath(name);
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		{
			qWarning() << "cannot write the temp project" << path;
			return QString();
		}
		file.write(xml.toUtf8());
		file.close();
		return path;
	}

	//! Loads \a path and requires that the load was not refused.
	void loadProject(const QString& path)
	{
		Song* song = Engine::getSong();
		song->loadProject(path);
		QVERIFY2(song->loadRefusal().isEmpty(), qPrintable(song->loadRefusal()));
	}

	//! Every note id in the loaded song, in document order.
	QVector<int> noteIds() const
	{
		QVector<int> ids;
		for (const Track* track : Engine::getSong()->tracks())
		{
			for (const Clip* clip : track->getClips())
			{
				const auto* midi = dynamic_cast<const MidiClip*>(clip);
				if (!midi) { continue; }
				for (const Note* note : midi->notes()) { ids << note->id(); }
			}
		}
		return ids;
	}

	//! The contract for one malformed stored id: both notes keep a valid,
	//! distinct constructor id, the kept ids are counted as load assignments
	//! (exactly 2: the track and clip carry honest ids and count nothing),
	//! the counter sits above every kept id, and a save/reopen round trip is
	//! clean (ids stable, nothing counted on the second load).
	void checkInvalidStoredIdsCounted(const QString& tag, const QString& storedId)
	{
		const QString path = writeTemp(
			QStringLiteral("neg-notes-%1.mmp").arg(tag),
			projectWithStoredNoteIds(storedId));
		loadProject(path);

		const QVector<int> ids = noteIds();
		QCOMPARE(ids.size(), 2);
		for (const int id : ids)
		{
			QVERIFY2(id >= 0, "a note kept a negative id from a malformed file");
		}
		QSet<int> distinct;
		for (const int id : ids) { distinct.insert(id); }
		QCOMPARE(distinct.size(), 2);

		QCOMPARE(ProjectIds::loadAssignments(), 2);
		QVERIFY2(ProjectIds::next() > ids[0] && ProjectIds::next() > ids[1],
			"the counter does not sit above a kept constructor id");

		const QString savedPath = m_dir.filePath(
			QStringLiteral("neg-notes-%1-saved.mmp").arg(tag));
		QVERIFY(Engine::getSong()->saveProjectFile(savedPath, false));
		loadProject(savedPath);
		QCOMPARE(noteIds(), ids);
		QCOMPARE(ProjectIds::loadAssignments(), 0);
	}

	//! The pinning case: ONE note, invalid stored id, no `next-id`. No
	//! duplicate exists for the repair pass to rescue, so a missing
	//! noteLoadAssignment at Note.cpp:713 surfaces exactly here - the kept
	//! constructor id is neither counted nor reserved above the counter,
	//! and the noted floor keeps it out of circulation only via the
	//! else branch. Compare with the single missing-id note, which takes
	//! the line-717 branch and must behave identically.
	void checkSingleInvalidStoredIdCounted(const QString& tag, const QString& storedId,
		bool missingId = false)
	{
		const QString path = writeTemp(
			QStringLiteral("neg1-%1.mmp").arg(tag),
			missingId ? projectWithSingleNoteNoId()
					: projectWithStoredSingleNoteId(storedId));
		loadProject(path);

		const QVector<int> ids = noteIds();
		QCOMPARE(ids.size(), 1);
		QVERIFY2(ids[0] >= 0, "the single note kept a negative id from a malformed file");
		QCOMPARE(ProjectIds::loadAssignments(), 1);
		QVERIFY2(ProjectIds::next() > ids[0],
			"the counter does not sit above the kept constructor id");

		const QString savedPath = m_dir.filePath(
			QStringLiteral("neg1-%1-saved.mmp").arg(tag));
		QVERIFY(Engine::getSong()->saveProjectFile(savedPath, false));
		loadProject(savedPath);
		QCOMPARE(noteIds(), ids);
		QCOMPARE(ProjectIds::loadAssignments(), 0);
	}

private slots:

	void initTestCase()
	{
		QVERIFY2(m_dir.isValid(), "no temporary directory for the generated projects");
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! THE REGRESSION (negative stored id).
	void negativeStoredIdsAreCountedAndReserved()
	{
		checkInvalidStoredIdsCounted(QStringLiteral("neg"),
			QStringLiteral("-1"));
	}

	//! The same else branch covers an unparseable stored id.
	void unparseableStoredIdsAreCountedAndReserved()
	{
		checkInvalidStoredIdsCounted(QStringLiteral("bad"),
			QStringLiteral("bogus"));
	}

	//! THE PINNING CASE (negative, single note): only the loadSettings
	//! else branch can count and reserve the kept id - no duplicate exists
	//! for the repair pass to rescue.
	void singleNegativeStoredIdIsCountedAndReserved()
	{
		checkSingleInvalidStoredIdCounted(QStringLiteral("neg1"),
			QStringLiteral("-1"));
	}

	//! The same single-note pin for an unparseable stored id.
	void singleUnparseableStoredIdIsCountedAndReserved()
	{
		checkSingleInvalidStoredIdCounted(QStringLiteral("bad1"),
			QStringLiteral("bogus"));
	}

	//! Control: a single note with NO id attribute takes the line-717
	//! branch and must count exactly once, same as the invalid-id cases.
	void singleMissingStoredIdIsCounted()
	{
		checkSingleInvalidStoredIdCounted(QStringLiteral("missing"), QString(), true);
	}
};

QTEST_GUILESS_MAIN(NegativeNoteIdTest)
#include "NegativeNoteIdTest.moc"
