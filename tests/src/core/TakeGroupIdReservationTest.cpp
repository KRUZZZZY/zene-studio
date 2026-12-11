/*
 * TakeGroupIdReservationTest.cpp - cluster new-p17-251: a take-group id read
 *                                  from a project file is RESERVED in the
 *                                  project-scoped id counter.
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

// A take group is named by an id from the same project counter the tracks,
// clips and notes draw from: MidiTakeRecorder::commitLoopTakes names a group
// after the clip that started it, SampleClip::newLaneClip after its source
// clip, and ClipLinks::allocateGroupId() hands one out for a link group. The
// number therefore outlives the clip that owned it. Delete the armed take clip
// and the takes that remain still wear its number, while no clip in the file
// names it any more.
//
// SPEC-stable-ids.md R3 is the rule this file holds: an id that has been handed
// out is never handed out again. Loading a clip observes `link`, and it must
// observe `takegroup` for the same reason. Without that reservation the only
// thing keeping such a number out of circulation is the file's own `next-id` -
// and a file does not always carry it (an older build drops the attribute it
// does not know and keeps the clip attribute it does). Once the counter is only
// the load walk's high-water mark, a NEW take group can be handed the number the
// surviving takes carry, and it silently joins their comp.
//
// This lives in its own file rather than in StableTrackIdsTest.cpp because that
// file is at Gate 7's 500-code-line limit (the same reason
// SampleClipWindowRemainderTest.cpp has its own target).

#include <QtTest>

#include <QFile>
#include <QTemporaryDir>

#include <limits>

#include "Clip.h"
#include "ClipLinks.h"
#include "Engine.h"
#include "MidiClip.h"
#include "ProjectIds.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

using namespace lmms;

namespace
{

/*! A project whose one midi clip is a member of take group \a group, and whose
 *  root carries \a nextId (absent when empty). No track and no clip carries an
 *  `id`, i.e. the shape a file has after it came back through a build that does
 *  not know this tree's `next-id` attribute: the counter is dropped, the clip's
 *  `takegroup` is kept. The clip that STARTED the group is not in the file -
 *  the takes that remain are what still name the group. */
QString projectWithTakeGroup(const QString& group, const QString& nextId = QString())
{
	return QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"1.2\" type=\"song\" creator=\"LMMS\" creatorversion=\"1.2.0\"%1>\n"
		"  <head/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track type=\"0\" name=\"A\" muted=\"0\">\n"
		"        <instrumenttrack/>\n"
		"        <midiclip steps=\"16\" name=\"take\" muted=\"0\" pos=\"0\" len=\"192\" type=\"0\" takegroup=\"%2\"/>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"  </song>\n"
		"</lmms-project>\n")
		.arg(nextId.isEmpty() ? QString() : QStringLiteral(" next-id=\"%1\"").arg(nextId), group);
}

} // namespace


class TakeGroupIdReservationTest : public QObject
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

	//! The loaded project's only clip, or nullptr when the file produced none.
	MidiClip* onlyMidiClip() const
	{
		for (Track* track : Engine::getSong()->tracks())
		{
			for (Clip* clip : track->getClips())
			{
				if (auto* midi = dynamic_cast<MidiClip*>(clip)) { return midi; }
			}
		}
		return nullptr;
	}

	//! Loads one case and returns the clip the file produced, or nullptr when it
	//! produced none (the caller checks - QVERIFY cannot live in a non-void
	//! function).
	MidiClip* loadTakeGroup(const QString& group, const QString& nextId)
	{
		loadProject(writeTemp(QStringLiteral("takegroup-%1-%2.mmp").arg(group, nextId),
			projectWithTakeGroup(group, nextId)));
		return onlyMidiClip();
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

	//! THE REGRESSION. A take-group id read from the file is reserved, so the
	//! number the surviving takes wear can never name a different, new group.
	void loadedTakeGroupIdIsReservedInTheCounter()
	{
		// (1) The file with no `next-id`: the counter is the walk's high-water
		// mark, so the loaded group id is the only thing that can reserve it.
		MidiClip* clip = loadTakeGroup(QStringLiteral("4242"), QString());
		QVERIFY2(clip != nullptr, "the project's midi clip did not load");
		QCOMPARE(clip->takeGroupId(), 4242);
		QVERIFY2(ProjectIds::next() > 4242,
			"a take-group id read from the file was not reserved in the counter");
		QVERIFY2(ClipLinks::allocateGroupId() != 4242,
			"a newly allocated take group reused the group id the file still carries");

		// (2) A counter behind its own ids (a stale `next-id`, the shape a merge
		// or an older writer leaves): the floor the loaded group id raises is
		// what keeps the number out of circulation, not the attribute.
		clip = loadTakeGroup(QStringLiteral("4242"), QStringLiteral("4242"));
		QVERIFY2(clip != nullptr, "the project's midi clip did not load");
		QCOMPARE(clip->takeGroupId(), 4242);
		QVERIFY2(ProjectIds::next() > 4242,
			"a stale next-id let a loaded take-group id come back");

		// (3) The normal path is unchanged: an honest counter is honoured as it
		// was - the group id it already sits above does not bump it - and the
		// member still round-trips its number.
		clip = loadTakeGroup(QStringLiteral("7"), QStringLiteral("5000"));
		QVERIFY2(clip != nullptr, "the project's midi clip did not load");
		QCOMPARE(clip->takeGroupId(), 7);
		QCOMPARE(ProjectIds::next(), 5000);

		// (4) Exhaustion: a group id at INT_MAX saturates the counter instead of
		// wrapping it negative, and is still reserved.
		const int maximum = std::numeric_limits<int>::max();
		clip = loadTakeGroup(QString::number(maximum), QString());
		QVERIFY2(clip != nullptr, "the project's midi clip did not load");
		QCOMPARE(clip->takeGroupId(), maximum);
		QCOMPARE(ProjectIds::next(), maximum);
	}
};

QTEST_GUILESS_MAIN(TakeGroupIdReservationTest)
#include "TakeGroupIdReservationTest.moc"
