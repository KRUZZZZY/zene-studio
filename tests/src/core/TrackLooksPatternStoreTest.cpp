/*
 * TrackLooksPatternStoreTest.cpp - a pattern-store track's chosen icon survives a project save
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (as published by the Free Software
 * Foundation, either version 2 of the License, or (at your option) any
 * later version.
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
 *
 */

/*! Luna cluster new-p14-351: the track header code (TrackLabelButton +
 *  applyTrackIcon) shows a chosen icon for any track, including a
 *  pattern-store track, but TrackLooks::save and shouldPersist only
 *  consulted the Song container, so a pattern-store track's icon was
 *  dropped from the saved project and lost on reopen. TrackKeyNames
 *  already checks both containers; TrackLooks must too. An icon for a
 *  track in neither container (deleted or never existed) is still not
 *  written. */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>

#include "Engine.h"
#include "PatternStore.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"
#include "TrackLooks.h"

using namespace lmms;

namespace
{

//! The <track-looks> element a save of the current icons writes into @a doc.
QDomElement savedLooks(QDomDocument& doc)
{
	QDomElement root = doc.createElement(QStringLiteral("root"));
	TrackLooks::instance().save(doc, root);
	return root.firstChildElement(QStringLiteral("track-looks"));
}

//! The icon @a looks carries for track @a id, or empty when it carries none.
QString savedIconOf(const QDomElement& looks, int id)
{
	for (QDomElement track = looks.firstChildElement(QStringLiteral("track")); !track.isNull();
		track = track.nextSiblingElement(QStringLiteral("track")))
	{
		if (track.attribute(QStringLiteral("id")).toInt() == id) { return track.attribute(QStringLiteral("icon")); }
	}
	return QString();
}

//! A track id no live track in either container carries.
int ghostTrackId()
{
	int highest = 0;
	for (const Track* track : Engine::getSong()->tracks()) { highest = qMax(highest, track->id()); }
	for (const Track* track : Engine::patternStore()->tracks()) { highest = qMax(highest, track->id()); }
	return highest + 100000;
}

} // namespace

class TrackLooksPatternStoreTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::getSong() != nullptr);
		QVERIFY(Engine::patternStore() != nullptr);
	}

	void cleanupTestCase()
	{
		TrackLooks::instance().clear();
		Engine::destroy();
	}

	void init() { TrackLooks::instance().clear(); }

	//! The bug: an icon chosen for a track that lives only in the pattern
	//! store (its header shows it) must be persisted and come back on load.
	void aPatternStoreTracksIconIsSaved()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::patternStore());
		QVERIFY(track != nullptr);
		QVERIFY(Engine::patternStore()->findTrackById(track->id()) == track);
		QVERIFY(Engine::getSong()->findTrackById(track->id()) == nullptr);  // pattern store only: the bug's case

		TrackLooks::instance().setIcon(track->id(), QStringLiteral("drums"));
		QVERIFY(TrackLooks::instance().shouldPersist());

		QDomDocument doc;
		const QDomElement looks = savedLooks(doc);
		QVERIFY(!looks.isNull());
		QCOMPARE(savedIconOf(looks, track->id()), QStringLiteral("drums"));

		TrackLooks::instance().clear();
		QVERIFY(TrackLooks::instance().icon(track->id()).isEmpty());
		TrackLooks::instance().load(looks);
		QCOMPARE(TrackLooks::instance().icon(track->id()), QStringLiteral("drums"));
	}

	//! No collateral change: a song track's icon still saves, and an icon
	//! for a track in neither container is still not written, alone or mixed in.
	void aSongTracksIconIsSavedAndAGhostTracksIconIsNot()
	{
		Track* songTrack = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(songTrack != nullptr);
		const int ghost = ghostTrackId();

		TrackLooks::instance().setIcon(songTrack->id(), QStringLiteral("guitar"));
		TrackLooks::instance().setIcon(ghost, QStringLiteral("ghost-icon"));
		QVERIFY(TrackLooks::instance().shouldPersist());

		QDomDocument doc;
		const QDomElement looks = savedLooks(doc);
		QVERIFY(!looks.isNull());
		QCOMPARE(savedIconOf(looks, songTrack->id()), QStringLiteral("guitar"));
		QVERIFY(savedIconOf(looks, ghost).isEmpty());

		TrackLooks::instance().clear();
		TrackLooks::instance().setIcon(ghost, QStringLiteral("ghost-icon"));
		QVERIFY(!TrackLooks::instance().shouldPersist());
		QDomDocument ghostDoc;
		QVERIFY(savedIconOf(savedLooks(ghostDoc), ghost).isEmpty());
	}
};

QTEST_GUILESS_MAIN(TrackLooksPatternStoreTest)
#include "TrackLooksPatternStoreTest.moc"
